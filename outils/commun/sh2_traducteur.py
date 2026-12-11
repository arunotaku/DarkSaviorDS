"""Traducteur statique SH-2 -> C (DS) et Python (vérification) pour les routines de Dark Savior.

Pour chaque fonction demandée, on suit le flot de contrôle à partir de son adresse d'entrée (les données des tables de
constantes ne sont jamais décodées), on découpe en blocs de base et on émet :
  - du C : une fonction `static void f_AAAAAAAA(Ctx *c)` par routine (boucle `switch (pc)`) ;
  - du Python équivalent (même texte d'expressions), exécutable sur le même modèle mémoire que sh2emu.

Appels : `bsr` -> appel direct ; `jsr @Rn` -> adresse connue si le registre vient d'un chargement de constante (ou d'un
vecteur de la RAM lu dans la capture), sinon appel dynamique `call_dyn(adresse)`. Une adresse hors de la liste des routines
traduites est un appel vide (`stub`), journalisé.

Usage en bibliothèque : voir `generer.py` pour la liste de routines, `verifier_traduction.py` pour les tests.
"""
import struct
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from adresses import A   # noqa: E402 (adresses du disque choisi, DS_FAMILLE)

M32 = 0xFFFFFFFF


def s8(x):
    return x - 256 if x & 0x80 else x


def s12(x):
    return x - 4096 if x & 0x800 else x


class Capture:
    def __init__(self, hi, lo):
        self.hi = hi
        self.lo = lo

    def r16(self, a):
        a &= 0x0FFFFFFF
        if 0x06000000 <= a < 0x06100000:
            o = a - 0x06000000
            return (self.hi[o] << 8) | self.hi[o + 1]
        if 0x00200000 <= a < 0x00300000:
            o = a - 0x00200000
            return (self.lo[o] << 8) | self.lo[o + 1]
        return 0

    def r32(self, a):
        return (self.r16(a) << 16) | self.r16(a + 2)


class Bloc:
    def __init__(self, adresse):
        self.adresse = adresse
        self.instr = []     # liste de (adresse, [statements])
        self.fin = None     # ('goto', adr) | ('cond', cond, adr_si_vrai, adr_sinon) | ('ret',) | ('suite', adr)


class Traducteur:
    """Traduit une fonction (entrée -> blocs) ; collecte aussi les appels pour parcourir le graphe."""

    def __init__(self, cap, sauts_internes=None, attentes=(), attentes_retour=()):
        self.cap = cap
        # Sauts calculés dont toutes les cibles sont dans la routine (aiguillage d'une boucle, copie déroulée) : {adresse du jmp :
        # cibles}. Traduits en saut interne (pc = TGT) : un appel suivi d'un retour ferait grandir la pile à chaque tour de boucle.
        self.sauts_internes = sauts_internes or {}
        # Débuts de boucles d'attente d'une variable posée par une interruption : ATTENTE(adresse) au début du bloc (une image).
        self.attentes = set(attentes)
        # Boucles d'attente qui ne durent que si la variable n'est pas encore posée (fin d'un DMA...) : ATTENTE(adresse) sur le saut
        # de retour seulement (une image par tour en trop).
        self.attentes_retour = set(attentes_retour)
        self._bloc_courant = None
        self.appels = set()      # adresses appelées statiquement
        self.dynamiques = set()  # appels dynamiques rencontrés (adresses d'instruction)

    # ------------------------------------------------------------------ décodage d'une instruction
    def effet(self, op, pc, consts):
        """Renvoie (stmts, type_flot, cibles) ; type_flot : None | 'bra' | 'bsr' | 'jsr' | 'jmp' | 'rts' | 'bt' | 'bf' | 'bts' | 'bfs'.
        stmts : liste de chaînes d'instructions (sémantique sans le branchement). `consts` : dict registre -> constante
        connue (suivi simple dans le bloc)."""
        n = (op >> 8) & 15
        m = (op >> 4) & 15
        d = op & 15
        i8 = op & 0xFF
        top = op >> 12
        R = lambda k: 'R[%d]' % k
        st = []
        if op == 0x0009:
            return [], None, None
        if op == 0x000B:
            return [], 'rts', None
        if top == 0xE:
            st.append('%s = %d;' % (R(n), s8(i8) & M32))
            consts[n] = s8(i8) & M32
            return st, None, None
        if top == 0x7:
            st.append('%s = add(%s, %d);' % (R(n), R(n), s8(i8) & M32))
            consts.pop(n, None)
            return st, None, None
        if top == 0x9:
            a = pc + 4 + i8 * 2
            v = self.cap.r16(a)
            if v & 0x8000:
                v |= 0xFFFF0000
            st.append('%s = %d;' % (R(n), v))
            consts[n] = v
            return st, None, None
        if top == 0xD:
            a = ((pc + 4) & ~3) + i8 * 4
            v = self.cap.r32(a)
            st.append('%s = %d;' % (R(n), v))
            consts[n] = v
            return st, None, None
        if top == 0x6:
            if d == 3:
                st.append('%s = %s;' % (R(n), R(m)))
                if m in consts:
                    consts[n] = consts[m]
                else:
                    consts.pop(n, None)
            elif d == 0:
                st.append('%s = rd8s(%s);' % (R(n), R(m)))
                consts.pop(n, None)
            elif d == 1:
                st.append('%s = rd16s(%s);' % (R(n), R(m)))
                consts.pop(n, None)
            elif d == 2:
                # vecteur : lecture d'un long à une adresse constante -> constante (RAM de la capture, tables de vecteurs)
                if m in consts and self._est_vecteur(consts[m]):
                    v = self.cap.r32(consts[m])
                    st.append('%s = rd32(%s);' % (R(n), R(m)))
                    consts[n] = v
                else:
                    st.append('%s = rd32(%s);' % (R(n), R(m)))
                    consts.pop(n, None)
            elif d == 4:
                st.append('%s = rd8s(%s);' % (R(n), R(m)))
                if n != m:
                    st.append('%s = add(%s, 1);' % (R(m), R(m)))
                consts.pop(n, None)
                consts.pop(m, None)
            elif d == 5:
                st.append('%s = rd16s(%s);' % (R(n), R(m)))
                if n != m:
                    st.append('%s = add(%s, 2);' % (R(m), R(m)))
                consts.pop(n, None)
                consts.pop(m, None)
            elif d == 6:
                st.append('%s = rd32(%s);' % (R(n), R(m)))
                if n != m:
                    st.append('%s = add(%s, 4);' % (R(m), R(m)))
                consts.pop(n, None)
                consts.pop(m, None)
            elif d == 7:
                st.append('%s = not_(%s);' % (R(n), R(m)))
                consts.pop(n, None)
            elif d == 8:
                st.append('%s = swapb(%s);' % (R(n), R(m)))
                consts.pop(n, None)
            elif d == 9:
                st.append('%s = swapw(%s);' % (R(n), R(m)))
                consts.pop(n, None)
            elif d == 10:
                st.append('%s = negc(%s);' % (R(n), R(m)))
                consts.pop(n, None)
            elif d == 11:
                st.append('%s = neg(%s);' % (R(n), R(m)))
                consts.pop(n, None)
            elif d == 12:
                st.append('%s = zx8(%s);' % (R(n), R(m)))
                consts.pop(n, None)
            elif d == 13:
                st.append('%s = zx16(%s);' % (R(n), R(m)))
                consts.pop(n, None)
            elif d == 14:
                st.append('%s = sx8(%s);' % (R(n), R(m)))
                consts.pop(n, None)
            elif d == 15:
                st.append('%s = sx16(%s);' % (R(n), R(m)))
                consts.pop(n, None)
            else:
                raise NotImplementedError('%04x en %08x' % (op, pc))
            return st, None, None
        if top == 0x2:
            if d == 0:
                st.append('wr8(%s, %s);' % (R(n), R(m)))
            elif d == 1:
                st.append('wr16(%s, %s);' % (R(n), R(m)))
            elif d == 2:
                st.append('wr32(%s, %s);' % (R(n), R(m)))
            elif d == 4:
                st.append('%s = add(%s, %d);' % (R(n), R(n), M32))
                st.append('wr8(%s, %s);' % (R(n), R(m)))
                consts.pop(n, None)
            elif d == 5:
                st.append('%s = add(%s, %d);' % (R(n), R(n), (-2) & M32))
                st.append('wr16(%s, %s);' % (R(n), R(m)))
                consts.pop(n, None)
            elif d == 6:
                st.append('%s = add(%s, %d);' % (R(n), R(n), (-4) & M32))
                st.append('wr32(%s, %s);' % (R(n), R(m)))
                consts.pop(n, None)
            elif d == 8:
                st.append('T = ((%s & %s) == 0);' % (R(n), R(m)))
            elif d == 9:
                st.append('%s = and_(%s, %s);' % (R(n), R(n), R(m)))
                consts.pop(n, None)
            elif d == 10:
                st.append('%s = xor(%s, %s);' % (R(n), R(n), R(m)))
                consts.pop(n, None)
            elif d == 11:
                st.append('%s = or_(%s, %s);' % (R(n), R(n), R(m)))
                consts.pop(n, None)
            elif d == 12:
                st.append('T = cmpstr(%s, %s);' % (R(n), R(m)))
            elif d == 13:
                st.append('%s = xtrct(%s, %s);' % (R(n), R(n), R(m)))
                consts.pop(n, None)
            elif d == 7:
                st.append('div0s(%s, %s);' % (R(n), R(m)))
            elif d == 14:
                st.append('MACL = mulu_w(%s, %s);' % (R(n), R(m)))
            elif d == 15:
                st.append('MACL = muls_w(%s, %s);' % (R(n), R(m)))
            else:
                raise NotImplementedError('%04x en %08x' % (op, pc))
            return st, None, None
        if top == 0x3:
            if d == 0:
                st.append('T = (%s == %s);' % (R(n), R(m)))
            elif d == 2:
                st.append('T = ge_u(%s, %s);' % (R(n), R(m)))
            elif d == 3:
                st.append('T = ge_s(%s, %s);' % (R(n), R(m)))
            elif d == 6:
                st.append('T = gt_u(%s, %s);' % (R(n), R(m)))
            elif d == 7:
                st.append('T = gt_s(%s, %s);' % (R(n), R(m)))
            elif d == 8:
                st.append('%s = sub(%s, %s);' % (R(n), R(n), R(m)))
                consts.pop(n, None)
            elif d == 12:
                st.append('%s = add(%s, %s);' % (R(n), R(n), R(m)))
                consts.pop(n, None)
            elif d == 13:
                st.append('dmuls(%s, %s);' % (R(n), R(m)))
            elif d == 5:
                st.append('dmulu(%s, %s);' % (R(n), R(m)))
            elif d == 14:
                st.append('%s = addc(%s, %s);' % (R(n), R(n), R(m)))
                consts.pop(n, None)
            elif d == 15:
                st.append('%s = addv(%s, %s);' % (R(n), R(n), R(m)))
                consts.pop(n, None)
            elif d == 10:
                st.append('%s = subc(%s, %s);' % (R(n), R(n), R(m)))
                consts.pop(n, None)
            elif d == 11:
                st.append('%s = subv(%s, %s);' % (R(n), R(n), R(m)))
                consts.pop(n, None)
            elif d == 4:
                st.append('%s = div1(%s, %s);' % (R(n), R(n), R(m)))
                consts.pop(n, None)
            else:
                raise NotImplementedError('%04x en %08x' % (op, pc))
            return st, None, None
        if top == 0x1:
            st.append('wr32(add(%s, %d), %s);' % (R(n), d * 4, R(m)))
            return st, None, None
        if top == 0x5:
            st.append('%s = rd32(add(%s, %d));' % (R(n), R(m), d * 4))
            consts.pop(n, None)
            return st, None, None
        if top == 0x0:
            if d == 4:
                st.append('wr8(add(%s, R[0]), %s);' % (R(n), R(m)))
            elif d == 5:
                st.append('wr16(add(%s, R[0]), %s);' % (R(n), R(m)))
            elif d == 6:
                st.append('wr32(add(%s, R[0]), %s);' % (R(n), R(m)))
            elif d == 12:
                st.append('%s = rd8s(add(%s, R[0]));' % (R(n), R(m)))
                consts.pop(n, None)
            elif d == 13:
                st.append('%s = rd16s(add(%s, R[0]));' % (R(n), R(m)))
                consts.pop(n, None)
            elif d == 14:
                st.append('%s = rd32(add(%s, R[0]));' % (R(n), R(m)))
                consts.pop(n, None)
            elif d == 7:
                st.append('MACL = mul_l(%s, %s);' % (R(n), R(m)))
            elif op & 0xF0FF == 0x0029:
                st.append('%s = T;' % R(n))
                consts.pop(n, None)
            elif op & 0xF0FF == 0x001A:
                st.append('%s = MACL;' % R(n))
                consts.pop(n, None)
            elif op & 0xF0FF == 0x000A:
                st.append('%s = MACH;' % R(n))
                consts.pop(n, None)
            elif op & 0xF0FF == 0x0012:
                st.append('%s = GBR;' % R(n))
                consts.pop(n, None)
            elif op & 0xF0FF == 0x0002:
                st.append('%s = T;' % R(n))
                consts.pop(n, None)
            elif op & 0xF0FF == 0x002A:
                st.append('%s = PR;' % R(n))
                consts.pop(n, None)
            elif d == 15:
                st.append('mac_l(%s, %s);' % (R(n), R(m)))
                st.append('%s = add(%s, 4);' % (R(n), R(n)))
                st.append('%s = add(%s, 4);' % (R(m), R(m)))
                consts.pop(n, None)
                consts.pop(m, None)
            elif op == 0x0019:
                st.append('div0u();')
            elif op == 0x0018:
                st.append('T = 1;')
            elif op == 0x0008:
                st.append('T = 0;')
            else:
                raise NotImplementedError('%04x en %08x' % (op, pc))
            return st, None, None
        if top == 0x4:
            sub = op & 0xFF
            if d == 15:
                st.append('mac_w(%s, %s);' % (R(n), R(m)))
                st.append('%s = add(%s, 2);' % (R(n), R(n)))
                st.append('%s = add(%s, 2);' % (R(m), R(m)))
                consts.pop(n, None)
                consts.pop(m, None)
                return st, None, None
            tab = {
                0x00: '%s = shll(%s);', 0x01: '%s = shlr(%s);', 0x04: '%s = rotl(%s);', 0x05: '%s = rotr(%s);',
                0x08: '%s = shl_n(%s, 2);', 0x09: '%s = shr_n(%s, 2);', 0x18: '%s = shl_n(%s, 8);',
                0x19: '%s = shr_n(%s, 8);', 0x28: '%s = shl_n(%s, 16);', 0x29: '%s = shr_n(%s, 16);',
                0x20: '%s = shll(%s);', 0x21: '%s = shar(%s);', 0x24: '%s = rotcl(%s);', 0x25: '%s = rotcr(%s);',
            }
            if sub in tab:
                st.append(tab[sub] % (R(n), R(n)))
                consts.pop(n, None)
            elif sub == 0x10:
                st.append('%s = sub(%s, 1);' % (R(n), R(n)))
                st.append('T = (%s == 0);' % R(n))
                consts.pop(n, None)
            elif sub == 0x11:
                st.append('T = ge_s(%s, 0);' % R(n))
            elif sub == 0x15:
                st.append('T = gt_s(%s, 0);' % R(n))
            elif d == 15:
                st.append('mac_w(%s, %s);' % (R(n), R(m)))
                st.append('%s = add(%s, 2);' % (R(n), R(n)))
                st.append('%s = add(%s, 2);' % (R(m), R(m)))
                consts.pop(n, None)
                consts.pop(m, None)
            elif sub == 0x1B:
                st.append('T = (rd8(%s) == 0);' % R(n))
                st.append('wr8(%s, or_(rd8(%s), 128));' % (R(n), R(n)))
            elif sub == 0x0B:
                return st, 'jsr', n
            elif sub == 0x2B:
                return st, 'jmp', n
            elif sub == 0x0E:
                st.append('T = %s & 1;' % R(n))
            elif sub == 0x1E:
                st.append('GBR = %s;' % R(n))
            elif sub == 0x2A:
                st.append('PR = %s;' % R(n))
            elif sub == 0x22:
                st.append('%s = add(%s, %d);' % (R(n), R(n), (-4) & M32))
                st.append('wr32(%s, PR);' % R(n))
                consts.pop(n, None)
            elif sub == 0x26:
                st.append('PR = rd32(%s);' % R(n))
                st.append('%s = add(%s, 4);' % (R(n), R(n)))
                consts.pop(n, None)
            elif sub == 0x03:
                st.append('%s = add(%s, %d);' % (R(n), R(n), (-4) & M32))
                st.append('wr32(%s, T);' % R(n))
                consts.pop(n, None)
            elif sub == 0x13:
                st.append('%s = add(%s, %d);' % (R(n), R(n), (-4) & M32))
                st.append('wr32(%s, GBR);' % R(n))
                consts.pop(n, None)
            elif sub == 0x07:
                st.append('T = rd32(%s) & 1;' % R(n))
                st.append('%s = add(%s, 4);' % (R(n), R(n)))
                consts.pop(n, None)
            elif sub == 0x17:
                st.append('GBR = rd32(%s);' % R(n))
                st.append('%s = add(%s, 4);' % (R(n), R(n)))
                consts.pop(n, None)
            elif sub == 0x0A:
                st.append('MACH = %s;' % R(n))
            elif sub == 0x1A:
                st.append('MACL = %s;' % R(n))
            elif sub == 0x12:
                st.append('%s = add(%s, %d);' % (R(n), R(n), (-4) & M32))
                st.append('wr32(%s, MACL);' % R(n))
                consts.pop(n, None)
            elif sub == 0x16:
                st.append('MACL = rd32(%s);' % R(n))
                st.append('%s = add(%s, 4);' % (R(n), R(n)))
                consts.pop(n, None)
            elif sub == 0x02:
                st.append('%s = add(%s, %d);' % (R(n), R(n), (-4) & M32))
                st.append('wr32(%s, MACH);' % R(n))
                consts.pop(n, None)
            elif sub == 0x06:
                st.append('MACH = rd32(%s);' % R(n))
                st.append('%s = add(%s, 4);' % (R(n), R(n)))
                consts.pop(n, None)
            else:
                raise NotImplementedError('%04x en %08x' % (op, pc))
            return st, None, None
        if top == 0x8:
            sub = n
            if sub == 0x0:
                st.append('wr8(add(%s, %d), R[0]);' % (R(m), d))
            elif sub == 0x1:
                st.append('wr16(add(%s, %d), R[0]);' % (R(m), d * 2))
            elif sub == 0x4:
                st.append('R[0] = rd8s(add(%s, %d));' % (R(m), d))
                consts.pop(0, None)
            elif sub == 0x5:
                st.append('R[0] = rd16s(add(%s, %d));' % (R(m), d * 2))
                consts.pop(0, None)
            elif sub == 0x8:
                st.append('T = (R[0] == %d);' % (s8(i8) & M32))
            elif sub in (0x9, 0xB, 0xD, 0xF):
                cible = (pc + 4 + s8(i8) * 2) & M32
                return st, {0x9: 'bt', 0xB: 'bf', 0xD: 'bts', 0xF: 'bfs'}[sub], cible
            else:
                raise NotImplementedError('%04x en %08x' % (op, pc))
            return st, None, None
        if top == 0xA:
            return st, 'bra', (pc + 4 + s12(op & 0xFFF) * 2) & M32
        if top == 0xB:
            return st, 'bsr', (pc + 4 + s12(op & 0xFFF) * 2) & M32
        if top == 0xC:
            sub = n
            if sub == 0x0:
                st.append('wr8(add(GBR, %d), R[0]);' % i8)
            elif sub == 0x1:
                st.append('wr16(add(GBR, %d), R[0]);' % (i8 * 2))
            elif sub == 0x2:
                st.append('wr32(add(GBR, %d), R[0]);' % (i8 * 4))
            elif sub == 0x4:
                st.append('R[0] = rd8s(add(GBR, %d));' % i8)
                consts.pop(0, None)
            elif sub == 0x5:
                st.append('R[0] = rd16s(add(GBR, %d));' % (i8 * 2))
                consts.pop(0, None)
            elif sub == 0x6:
                st.append('R[0] = rd32(add(GBR, %d));' % (i8 * 4))
                consts.pop(0, None)
            elif sub == 0x7:
                v = (((pc + 4) & ~3) + i8 * 4) & M32
                st.append('R[0] = %d;' % v)
                consts[0] = v
            elif sub == 0x8:
                st.append('T = ((R[0] & %d) == 0);' % i8)
            elif sub == 0x9:
                st.append('R[0] = and_(R[0], %d);' % i8)
                consts.pop(0, None)
            elif sub == 0xA:
                st.append('R[0] = xor(R[0], %d);' % i8)
                consts.pop(0, None)
            elif sub == 0xB:
                st.append('R[0] = or_(R[0], %d);' % i8)
                consts.pop(0, None)
            elif sub == 0xC:
                st.append('T = ((rd8(add(GBR, R[0])) & %d) == 0);' % i8)
            elif sub == 0xD:
                st.append('wr8(add(GBR, R[0]), and_(rd8(add(GBR, R[0])), %d));' % i8)
            elif sub == 0xE:
                st.append('wr8(add(GBR, R[0]), xor(rd8(add(GBR, R[0])), %d));' % i8)
            elif sub == 0xF:
                st.append('wr8(add(GBR, R[0]), or_(rd8(add(GBR, R[0])), %d));' % i8)
            else:
                raise NotImplementedError('%04x en %08x' % (op, pc))
            return st, None, None
        raise NotImplementedError('opcode %04x en %08x' % (op, pc))

    def _est_vecteur(self, a):
        a &= 0x0FFFFFFF
        return 0x0600C000 <= a < A(0x0600C200) or 0x00292000 <= a < 0x00293000 or 0x0602400 <= a < 0x0602410 or a in (
            0x06024004, 0x06024008, 0x0602400C, 0x06024010, 0x06024014, 0x06024018, 0x0602401C, 0x06024034)

    # ------------------------------------------------------------------ une fonction
    def fonction(self, entree):
        """Renvoie la liste des blocs de la fonction qui commence en `entree`."""
        cap = self.cap
        a_faire = [entree]
        vus = set()
        blocs = {}
        while a_faire:
            adr = a_faire.pop()
            if adr in vus:
                continue
            vus.add(adr)
            blocs[adr] = self._bloc(adr, a_faire)
        return blocs

    def _bloc(self, debut, a_faire):
        cap = self.cap
        b = Bloc(debut)
        if debut != self._entree and debut in self.arrets:
            b.fin = ('ret',)
            return b
        consts = {}
        pc = debut
        while True:
            op = cap.r16(pc)
            stmts, flot, cible = self.effet(op, pc, consts)
            if flot is None:
                b.instr.append((pc, stmts))
                pc += 2
                # si l'instruction suivante est déjà un début de bloc connu, on s'arrête (suite)
                if pc in self._leaders:
                    b.fin = ('suite', pc)
                    a_faire.append(pc)
                    return b
                continue
            # instruction de flot : traiter le delay slot
            ds_stmts = []
            if flot not in ('bt', 'bf'):
                ds_op = cap.r16(pc + 2)
                ds_stmts, ds_flot, _ = self.effet(ds_op, pc + 2, dict(consts))
                if ds_flot is not None:
                    raise NotImplementedError('branchement dans un delay slot en %08x' % pc)
            if flot == 'rts':
                b.instr.append((pc, []))
                b.instr.append((pc + 2, ds_stmts))
                b.fin = ('ret',)
                return b
            if flot in ('bra',):
                b.instr.append((pc, []))
                b.instr.append((pc + 2, ds_stmts))
                b.fin = ('goto', cible)
                a_faire.append(cible)
                return b
            if flot == 'jmp':
                b.instr.append((pc, ['TGT = R[%d];' % cible]))
                b.instr.append((pc + 2, ds_stmts))
                if pc in self.sauts_internes:
                    b.fin = ('jmp_interne', tuple(self.sauts_internes[pc]))
                    a_faire.extend(self.sauts_internes[pc])
                    return b
                b.fin = ('jmp_dyn',)
                self.dynamiques.add(pc)
                return b
            if flot in ('bsr', 'jsr'):
                if flot == 'bsr':
                    cib = cible
                    b.instr.append((pc, []))
                    b.instr.append((pc + 2, ds_stmts))
                    b.instr.append((pc + 2, ['CALL(%d);' % cib]))
                    self.appels.add(cib)
                else:
                    reg = cible
                    if reg in consts:
                        cib = consts[reg]
                        b.instr.append((pc, ['TGT = R[%d];' % reg]))
                        b.instr.append((pc + 2, ds_stmts))
                        b.instr.append((pc + 2, ['CALL(%d);' % cib]))
                        self.appels.add(cib)
                    else:
                        b.instr.append((pc, ['TGT = R[%d];' % reg]))
                        b.instr.append((pc + 2, ds_stmts))
                        b.instr.append((pc + 2, ['CALL_DYN(TGT);']))
                        self.dynamiques.add(pc)
                suite = pc + 4
                b.fin = ('suite', suite)
                a_faire.append(suite)
                return b
            # branchements conditionnels
            if flot in ('bt', 'bf'):
                b.instr.append((pc, []))
                cond = 'T' if flot == 'bt' else '(not_t())'
                b.fin = ('cond', flot, cible, pc + 2)
                a_faire.append(cible)
                a_faire.append(pc + 2)
                return b
            if flot in ('bts', 'bfs'):
                b.instr.append((pc, ['COND = T;' if flot == 'bts' else 'COND = (1 - T);']))
                b.instr.append((pc + 2, ds_stmts))
                b.fin = ('cond_delai', cible, pc + 4)
                a_faire.append(cible)
                a_faire.append(pc + 4)
                return b
            raise NotImplementedError(flot)

    _leaders = set()
    # Arrêts : adresses où une routine qui y arrive (suite ou saut) rend la main (return), sauf si c'est son entrée. Ex. init du jeu
    # 0x0600CAF8 -> boucle d'image 0x0600CB88, exécutée ensuite par saturn_rt.c (corps_jeu) : generer_saturn_c.py, ARRETS.
    arrets = frozenset()
    _entree = None

    def preparer(self, entree):
        """Premier passage : repère tous les débuts de blocs (cibles de branchement) pour couper les blocs correctement."""
        cap = self.cap
        self._entree = entree
        leaders = {entree}
        vus = set()
        pile = [entree]
        while pile:
            pc = pile.pop()
            if pc in vus:
                continue
            while True:
                if pc in vus:
                    break
                if pc != entree and pc in self.arrets:   # arrêt : début de bloc, rien au-delà
                    leaders.add(pc)
                    break
                vus.add(pc)
                op = cap.r16(pc)
                _, flot, cible = self.effet(op, pc, {})
                if flot is None:
                    pc += 2
                    continue
                if flot == 'jmp':
                    for c in self.sauts_internes.get(pc, ()):
                        leaders.add(c)
                        pile.append(c)
                    break
                if flot == 'rts':
                    break
                if flot == 'bra':
                    leaders.add(cible)
                    pile.append(cible)
                    break
                if flot in ('bsr', 'jsr'):
                    leaders.add(pc + 4)
                    pc += 4
                    continue
                leaders.add(cible)
                pile.append(cible)
                if flot in ('bt', 'bf'):
                    leaders.add(pc + 2)
                    pc += 2
                else:
                    leaders.add(pc + 4)
                    pc += 4
                continue
        self._leaders = leaders
        return leaders

    # ------------------------------------------------------------------ émission
    def emettre(self, entree, langage):
        """Renvoie le texte d'une fonction traduite (langage : 'c' ou 'py')."""
        self.preparer(entree)
        blocs = self.fonction(entree)
        if langage == 'c':
            return self._emettre_c(entree, blocs)
        L = []
        nom = 'f_%08X' % entree
        if langage == 'c':
            L.append('static void %s(void) {' % nom)
            L.append('\tuint32_t pc = 0x%08X, TGT = 0, COND = 0;' % entree)
            L.append('\t(void)TGT; (void)COND;')
            L.append('\tfor (;;) switch (pc) {')
            ind = '\t'
        else:
            L.append('def %s(E):' % nom)
            L.append('    pc = 0x%08X' % entree)
            L.append('    TGT = COND = 0')
            L.append('    while True:')
            ind = '        '
        first = True
        for adr in sorted(blocs):
            b = blocs[adr]
            if langage == 'c':
                L.append('\tcase 0x%08X:' % adr)
            else:
                L.append('%s%sif pc == 0x%08X:' % (ind, '' if first else 'el', adr))
                first = False
            pre = '\t\t' if langage == 'c' else ind + '    '
            self._bloc_courant = adr
            if adr in self.attentes:
                L.append(pre + ('ATTENTE(0x%08XU);' % adr if langage == 'c' else 'E.attente(0x%08X)' % adr))
            for (a, stmts) in b.instr:
                for s in stmts:
                    L.append(pre + self._stmt(s, langage))
            f = b.fin
            if f[0] == 'ret':
                L.append(pre + ('return;' if langage == 'c' else 'return'))
            elif f[0] in ('goto', 'suite'):
                L.append(pre + self._saut(f[1], langage))
            elif f[0] == 'cond':
                _, kind, cible, suite = f
                cond = 'T' if kind == 'bt' else '!T'
                if langage == 'py':
                    cond = 'T' if kind == 'bt' else 'not T'
                    cond = ('E.T' if kind == 'bt' else 'not E.T')
                if langage == 'c':
                    L.append(pre + 'if (%s) { %s }' % ('T' if kind == 'bt' else '!T', self._saut(cible, 'c')))
                else:
                    L.append(pre + 'if %s:' % cond)
                    L.append(pre + '    ' + self._saut(cible, 'py'))
                    L.append(pre + 'else:')
                    L.append(pre + '    ' + self._saut(suite, 'py'))
                    continue
                L.append(pre + self._saut(suite, langage))
            elif f[0] == 'cond_delai':
                _, cible, suite = f
                if langage == 'c':
                    L.append(pre + 'if (COND) { %s }' % self._saut(cible, 'c'))
                    L.append(pre + self._saut(suite, 'c'))
                else:
                    L.append(pre + 'if COND:')
                    L.append(pre + '    ' + self._saut(cible, 'py'))
                    L.append(pre + 'else:')
                    L.append(pre + '    ' + self._saut(suite, 'py'))
            elif f[0] == 'jmp_dyn':
                L.append(pre + ('SAUT_DYN(TGT); return;' if langage == 'c' else 'E.jmp_dyn(TGT); return'))
            elif f[0] == 'jmp_interne':
                if langage == 'c':
                    L.append(pre + 'if (%s) { pc = TGT; continue; }' % ' || '.join('TGT == 0x%08XU' % c for c in f[1]))
                    L.append(pre + 'SAUT_DYN(TGT); return;')
                else:
                    L.append(pre + 'if TGT in (%s,):' % ', '.join('0x%08X' % c for c in f[1]))
                    L.append(pre + '    pc = TGT; continue')
                    L.append(pre + 'E.jmp_dyn(TGT); return')
        if langage == 'c':
            L.append('\tdefault: return;')
            L.append('\t}')
            L.append('}')
        return '\n'.join(L)

    # Texte C (docs/ram.md) : un bloc = une étiquette L_<adresse>, sauts par goto, bloc
    # suivant atteint sans saut. Avant : for (;;) switch (pc) et « pc = X; continue; » (tables de saut de chaque switch, ~93 Ko,
    # et répartiteur à chaque bloc). Même ordre des instructions, mêmes sauts : seule la façon d'aller au bloc change.
    # Étiquettes toutes écrites (unused : pas d'avertissement) : « CALL(x);\nL_<retour>: » reste repérable (ECRANS_SCRIPT).
    def _emettre_c(self, entree, blocs):
        ordre = sorted(blocs)
        L = ['static void f_%08X(void) {' % entree,
             '\tuint32_t TGT = 0, COND = 0;',
             '\t(void)TGT; (void)COND;']
        if ordre[0] != entree:
            L.append('\tgoto L_%08X;' % entree)
        for i, adr in enumerate(ordre):
            suivant = ordre[i + 1] if i + 1 < len(ordre) else None
            b = blocs[adr]
            self._bloc_courant = adr
            L.append('L_%08X: __attribute__((unused));' % adr)
            if adr in self.attentes:
                L.append('\tATTENTE(0x%08XU);' % adr)
            for (a, stmts) in b.instr:
                for s in stmts:
                    L.append('\t' + self._c(s))
            f = b.fin
            if f[0] == 'ret':
                L.append('\treturn;')
            elif f[0] in ('goto', 'suite'):
                L.append('\t' + self._saut_c(f[1], suivant))
            elif f[0] == 'cond':
                _, kind, cible, suite = f
                L.append('\tif (%s) { %s }' % ('T' if kind == 'bt' else '!T', self._saut_c(cible)))
                L.append('\t' + self._saut_c(suite, suivant))
            elif f[0] == 'cond_delai':
                _, cible, suite = f
                L.append('\tif (COND) { %s }' % self._saut_c(cible))
                L.append('\t' + self._saut_c(suite, suivant))
            elif f[0] == 'jmp_dyn':
                # jmp @Rn : saut, pas un appel : la cible est notée et exécutée par l'appelant (SAUT_DYN, saturn_rt.h) ;
                # avant, CALL_DYN empilait un cadre par saut (Thumb : pas d'appel terminal) et l'interpréteur de script 0x06019A1E
                # remplissait la pile (explosion du tube 013_04, docs/ram.md).
                L.append('\tSAUT_DYN(TGT); return;')
            elif f[0] == 'jmp_interne':
                L.append('\tswitch (TGT) {')
                for c in sorted(set(f[1])):
                    L.append('\tcase 0x%08XU: goto L_%08X;' % (c, c))
                L.append('\t}')
                L.append('\tSAUT_DYN(TGT); return;')
        L.append('}')
        return '\n'.join(L)

    def _saut_c(self, adr, suivant=None):
        """goto vers le bloc adr ; rien si adr est le bloc suivant (suivant=None : toujours un goto, ex. dans un if)."""
        retour = adr in self.attentes_retour and self._bloc_courant is not None and adr <= self._bloc_courant
        if retour:
            return 'ATTENTE(0x%08XU); goto L_%08X;' % (adr, adr)
        if adr == suivant:
            return '// suite'
        return 'goto L_%08X;' % adr

    def _saut(self, adr, langage):
        retour = adr in self.attentes_retour and self._bloc_courant is not None and adr <= self._bloc_courant
        if langage == 'c':
            return ('ATTENTE(0x%08XU); ' % adr if retour else '') + 'pc = 0x%08XU; continue;' % adr
        return ('E.attente(0x%08X); ' % adr if retour else '') + 'pc = 0x%08X; continue' % adr

    def _stmt(self, s, langage):
        if langage == 'c':
            return self._c(s)
        return self._py(s)

    # --- texte C : registres via c->R[], T via c->T, GBR/PR/MAC dans le contexte ---
    def _c(self, s):
        import re
        return re.sub(r'CALL\((\d+)\);', lambda m: 'CALL(0x%08XU);' % int(m.group(1)), s)

    # --- texte Python : E = émulateur-contexte, fonctions importées localement ---
    def _py(self, s):
        import re
        s = re.sub(r'\bT = ', 'E.T = ', s)
        s = re.sub(r'= T;', '= E.T;', s)
        s = re.sub(r', T\)', ', E.T)', s)
        s = s.replace('(1 - T)', '(1 - E.T)')
        s = re.sub(r'\bR\[', 'E.R[', s)
        s = s.replace('GBR', 'E.gbr').replace('MACL', 'E.macl').replace('MACH', 'E.mach').replace('PR', 'E.pr')
        s = s.replace('CALL_DYN(TGT)', 'E.call_dyn(TGT)')
        s = re.sub(r'CALL\((\d+)\);', lambda m: 'E.call_static(0x%08X)' % int(m.group(1)), s)
        s = re.sub(r'(?<![\w.])(rd8s|rd16s|rd8|rd32|wr8|wr16|wr32|shll|shlr|shar|rotl|rotr|rotcl|rotcr|dmuls|dmulu)\(', lambda m: 'E.' + m.group(1) + '(', s)
        s = re.sub(r'(?<![\w.])(add|sub|and_|or_|xor|not_|neg|shl_n|shr_n|sx8|sx16|zx8|zx16|swapb|swapw|xtrct|cmpstr|ge_u|ge_s|gt_u|gt_s|mulu_w|muls_w|mul_l)\(', lambda m: 'E.' + m.group(1) + '(', s)
        s = re.sub(r'(?<![\w.])(addc|addv|subc|subv|div1|negc|div0s|div0u|mac_l|mac_w)\(', lambda m: 'E.' + m.group(1) + '(', s)
        s = s.replace('E.T = ((', 'E.T = int((').replace('E.T = (', 'E.T = int(')
        if s.endswith(';'):
            s = s[:-1]
        return s
