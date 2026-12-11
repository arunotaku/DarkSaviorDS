"""Traduit le pilote son 68000 de Dark Savior (PROGRAM.451, « Climax_SegaSaturn_SoundDriver_Ver1.02b ») en C, instruction par
instruction, pour l'ARM7 de la DS (ds/arm7/source/pilote_son.c, généré, non versionné : code du jeu).

Usage : python m68k_traducteur.py listing.txt PROGRAM.451 sortie.c

Entrée : listing.txt de m68k_desassembleur.py (adresse, octets, instruction, écrits comme Ghidra ; en-têtes « ; ---- nom » des
routines). Les déplacements relatifs au PC sont recalculés depuis les octets du fichier (vérifiés contre le texte du listing).

Modèle (ds/arm7/source/son7.h) : registres D[8] / A[8] et drapeaux du 68000 en variables globales, mémoire par p68_lire8/16/32 et
p68_ecrire8/16/32 (RAM son et registres du SCSP, scsp_ds.c). Chaque routine devient une fonction C ; bsr / jsr = appel (une adresse
de retour factice est empilée pour garder les décalages de pile), rts = return. Les drapeaux ne sont calculés que s'ils peuvent être
lus (analyse de vivacité dans la routine ; un appel ou un rts les lit tous).
docs/son.md
"""
import re
import os
import struct
import sys

# Boucle du pilote (0x0000066A) : la mise en route s'arrête où la boucle commence (0x0A86) ; un tour de boucle (0x0A86-0x0B62, minuteries
# A et B du SCSP, boîte aux lettres) devient la routine p68_tour, appelée par l'ARM7 à chaque réveil (son7.c). Le saut de fin de tour
# (bra.w 0x0A86 en 0x0B62) devient un retour.
TOUR, FIN_TOUR = 0x0A86, 0x0B62
# Code du pilote : vecteurs d'exception (0x242-0x637, jamais atteints : interruptions du 68000 masquées, SR = 0x2700/0x2500) ignorés.
DEBUT_CODE = 0x0638
# Tables de sauts (adresse, entrées) : jsr (An) après movea.w (table,PC,Dn) : commandes de la boîte aux lettres, événements SMDV.
TABLES = [(0x0C58, 7), (0x1AA0, 32)]


def s16(x):
    return x - 0x10000 if x & 0x8000 else x


def s8(x):
    return x - 0x100 if x & 0x80 else x


class Instr:
    def __init__(self, adr, octets, texte, routine):
        self.adr, self.octets, self.texte, self.routine = adr, octets, texte, routine
        p = texte.split(' ', 1)
        self.mnem = p[0]
        self.ops = separer(p[1]) if len(p) > 1 else []
        self.taille = len(octets) // 2


def separer(s):
    res, cur, prof = [], '', 0
    for c in s:
        if c in '({':
            prof += 1
        if c in ')}':
            prof -= 1
        if c == ',' and prof == 0:
            res.append(cur.strip())
            cur = ''
        else:
            cur += c
    if cur.strip():
        res.append(cur.strip())
    return res


def nombre(s):
    s = s.strip()
    neg = s.startswith('-')
    v = int(s.lstrip('-'), 0)
    return -v if neg else v


TYPES = {'b': ('uint8_t', 0xFF, 8), 'w': ('uint16_t', 0xFFFF, 16), 'l': ('uint32_t', 0xFFFFFFFF, 32)}
SIGNE = {'b': 'int8_t', 'w': 'int16_t', 'l': 'int32_t'}


class Traducteur:
    def __init__(self, instrs, binaire):
        self.instrs = instrs
        self.par_adr = {i.adr: i for i in instrs}
        self.bin = binaire
        self.routines = {}   # début -> nom

    # --- opérandes -----------------------------------------------------------------------------------------------------------
    def reg(self, s):
        """'D0w' -> ('D', 0) ; 'A1' / 'SP' -> ('A', n)."""
        s = s.strip()
        if s == 'SP':
            return ('A', 7)
        m = re.fullmatch(r'([DA])([0-7])[wb]?', s)
        return (m.group(1), int(m.group(2))) if m else None

    def ext_pc(self, ins, rang):
        """Adresse du mot d'extension n° rang (0 = premier) de l'instruction."""
        return ins.adr + 2 + 2 * rang

    def operande(self, ins, s, taille, rang_ext):
        """Renvoie (genre, données) : ('dreg', n), ('areg', n), ('imm', v), ('mem', expr_adresse, pre, post)."""
        s = s.strip()
        r = self.reg(s)
        if r:
            return ('dreg' if r[0] == 'D' else 'areg', r[1])
        if s.startswith('#'):
            return ('imm', nombre(s[1:]) & TYPES[taille][1] if taille else nombre(s[1:]))
        m = re.fullmatch(r'\((0x[0-9a-f]+)\)\.([wl])', s)
        if m:
            return ('mem', '0x%XU' % (int(m.group(1), 16) & 0xFFFFFF), None, None)
        m = re.fullmatch(r'\(([AS][0-7P]?)\)', s)
        if m:
            return ('mem', 'A[%d]' % self.reg(m.group(1))[1], None, None)
        m = re.fullmatch(r'\(([AS][0-7P]?)\)\+', s)
        if m:
            return ('mem', 'A[%d]' % self.reg(m.group(1))[1], None, self.reg(m.group(1))[1])
        m = re.fullmatch(r'-\(([AS][0-7P]?)\)', s)
        if m:
            return ('mem', 'A[%d]' % self.reg(m.group(1))[1], self.reg(m.group(1))[1], None)
        m = re.fullmatch(r'\((-?0x[0-9a-f]+),PC\)', s)
        if m:   # (d16,PC) : adresse = mot d'extension + d16
            e = self.ext_pc(ins, rang_ext)
            d = s16(struct.unpack('>H', self.bin[e:e + 2])[0])
            assert d == nombre(m.group(1)), (hex(ins.adr), ins.texte)
            return ('mem', '0x%XU' % ((e + d) & 0xFFFFFF), None, None)
        m = re.fullmatch(r'\((0x[0-9a-f]+),PC,([DA][0-7])(w?)\*0x1\)', s)
        if m:   # (d8,PC,Xn) : Ghidra affiche l'adresse finale
            e = self.ext_pc(ins, rang_ext)
            ext = struct.unpack('>H', self.bin[e:e + 2])[0]
            base = (e + s8(ext & 0xFF)) & 0xFFFFFF
            assert base == int(m.group(1), 16), (hex(ins.adr), ins.texte, hex(base))
            assert (ext >> 11) & 1 == (0 if m.group(3) == 'w' else 1)
            return ('mem', '(0x%XU + %s)' % (base, self.index(m.group(2), m.group(3))), None, None)
        m = re.fullmatch(r'\((-?0x[0-9a-f]+),([AS][0-7P]?)\)', s)
        if m:
            d = nombre(m.group(1))
            return ('mem', '(A[%d] + %d)' % (self.reg(m.group(2))[1], d) if d else 'A[%d]' % self.reg(m.group(2))[1], None, None)
        m = re.fullmatch(r'\((-?0x[0-9a-f]+),([AS][0-7P]?),([DA][0-7])(w?)\*0x1\)', s)
        if m:
            d = nombre(m.group(1))
            return ('mem', '(A[%d] + %d + %s)' % (self.reg(m.group(2))[1], d, self.index(m.group(3), m.group(4))), None, None)
        raise NotImplementedError('%X : opérande %r (%s)' % (ins.adr, s, ins.texte))

    def index(self, r, w):
        reg = ('D' if r[0] == 'D' else 'A') + '[%s]' % r[1]
        return '(uint32_t)(int32_t)(int16_t)%s' % reg if w else reg

    def nb_ext(self, op):
        """Mots d'extension d'un opérande (pour situer celui du 2e opérande)."""
        if op[0] in ('dreg', 'areg'):
            return 0
        return None   # calculé à part

    def lire(self, op, taille, pre_ok=True):
        """Expression C (non signée, de la taille) d'un opérande source. Les effets (pré/post) sont rendus à part."""
        g = op[0]
        t = TYPES[taille][0]
        if g == 'dreg':
            return '(%s)D[%d]' % (t, op[1]) if taille != 'l' else 'D[%d]' % op[1]
        if g == 'areg':
            return '(%s)A[%d]' % (t, op[1]) if taille != 'l' else 'A[%d]' % op[1]
        if g == 'imm':
            return '0x%XU' % (op[1] & TYPES[taille][1])
        return 'p68_lire%d(%s)' % (TYPES[taille][2], op[1])

    def pas(self, taille, reg):
        n = {'b': 1, 'w': 2, 'l': 4}[taille]
        return 2 if (n == 1 and reg == 7) else n

    def avant(self, op, taille):
        """Prédécrément (rendu avant l'accès)."""
        if op[0] == 'mem' and op[2] is not None:
            return 'A[%d] -= %d; ' % (op[2], self.pas(taille, op[2]))
        return ''

    def apres(self, op, taille):
        if op[0] == 'mem' and op[3] is not None:
            return ' A[%d] += %d;' % (op[3], self.pas(taille, op[3]))
        return ''

    def ecrire(self, op, taille, expr):
        g = op[0]
        if g == 'dreg':
            if taille == 'l':
                return 'D[%d] = %s;' % (op[1], expr)
            m = TYPES[taille][1]
            return 'D[%d] = (D[%d] & 0x%XU) | ((uint32_t)(%s) & 0x%XU);' % (op[1], op[1], 0xFFFFFFFF ^ m, expr, m)
        if g == 'areg':
            return 'A[%d] = %s;' % (op[1], expr)
        if g == 'mem':
            return 'p68_ecrire%d(%s, %s);' % (TYPES[taille][2], op[1], expr)
        raise NotImplementedError('écriture %r' % (op,))

    def ext_mots(self, ins, op_texte):
        """Nombre de mots d'extension de l'opérande (texte)."""
        s = op_texte.strip()
        if self.reg(s) or s.startswith('{') or s in ('SR',):
            return 0
        if s.startswith('#'):
            b = ins.mnem.split('.')[0]
            if b in ('addq', 'subq', 'moveq', 'lsl', 'lsr', 'asr', 'asl'):
                return 0
            if b == 'btst':
                return 1
            return None   # dépend de la taille
        if re.fullmatch(r'\(0x[0-9a-f]+\)\.w', s):
            return 1
        if re.fullmatch(r'\(0x[0-9a-f]+\)\.l', s):
            return 2
        if re.fullmatch(r'-?\(([AS][0-7P]?)\)\+?', s):
            return 0
        return 1

    def ops_instr(self, ins, taille):
        """Opérandes analysés (source, destination) avec le bon mot d'extension pour chacun."""
        res, rang = [], 0
        for o in ins.ops:
            res.append(self.operande(ins, o, taille, rang))
            n = self.ext_mots(ins, o)
            if n is None:
                n = 2 if taille == 'l' else 1
            rang += n
        return res

    # --- drapeaux ------------------------------------------------------------------------------------------------------------
    @staticmethod
    def drapeaux_nz(res, taille, vivants, cv0=True):
        """N, Z depuis le résultat ; V = C = 0 (move, and, or, tst...)."""
        st = SIGNE[taille]
        L = []
        if 'Z' in vivants:
            L.append('fZ = (%s)%s == 0;' % (TYPES[taille][0], res))
        if 'N' in vivants:
            L.append('fN = (%s)%s < 0;' % (st, res))
        if cv0:
            if 'V' in vivants:
                L.append('fV = 0;')
            if 'C' in vivants:
                L.append('fC = 0;')
        return ' '.join(L)

    # --- traduction d'une instruction ----------------------------------------------------------------------------------------
    def traduire(self, ins, vivants, routine):
        mn = ins.mnem
        base, _, taille = mn.partition('.')
        taille = taille or None
        t = lambda: TYPES[taille][0]
        o = ins.ops
        A = self.adr_label

        if base in ('move', 'movea') and o and o[0] == 'SR' or (base == 'move' and len(o) == 2 and o[1] == 'SR'):
            return '/* %s : niveau d\'interruption du 68000, sans objet */' % ins.texte
        if base == 'moveq':
            d = self.reg(o[1])[1]
            v = nombre(o[0].lstrip('#')) & 0xFF
            v = v - 0x100 if v & 0x80 else v
            return 'D[%d] = 0x%XU;' % (d, v & 0xFFFFFFFF) + ' ' + self.drapeaux_nz('D[%d]' % d, 'l', vivants)
        if base == 'lea':
            src, dst = self.ops_instr(ins, 'l')
            return 'A[%d] = %s;' % (dst[1], src[1])
        if base == 'movem':
            return self.movem(ins, taille)
        if base in ('move', 'movea'):
            src, dst = self.ops_instr(ins, taille)
            code = self.avant(src, taille) + 'v = %s;' % self.lire(src, taille) + self.apres(src, taille)
            if base == 'movea' or dst[0] == 'areg':
                code += ' ' + ('A[%d] = (uint32_t)(int32_t)(int16_t)v;' % dst[1] if taille == 'w' else 'A[%d] = v;' % dst[1])
                return code
            code += ' ' + self.avant(dst, taille) + self.ecrire(dst, taille, 'v') + self.apres(dst, taille)
            return code + ' ' + self.drapeaux_nz('v', taille, vivants)
        if base == 'clr':
            (dst,) = self.ops_instr(ins, taille)
            return self.avant(dst, taille) + self.ecrire(dst, taille, '0') + self.apres(dst, taille) + ' ' + \
                ' '.join(x for x in ('fZ = 1;' if 'Z' in vivants else '', 'fN = 0;' if 'N' in vivants else '',
                                     'fV = 0;' if 'V' in vivants else '', 'fC = 0;' if 'C' in vivants else '') if x)
        if base == 'tst':
            (src,) = self.ops_instr(ins, taille)
            return self.avant(src, taille) + 'v = %s;' % self.lire(src, taille) + self.apres(src, taille) + ' ' + \
                self.drapeaux_nz('v', taille, vivants)
        if base in ('cmp', 'cmpi', 'cmpa'):
            src, dst = self.ops_instr(ins, taille)
            if base == 'cmpa':
                code = 'v = %s; w = A[%d];' % (self.lire(src, taille), dst[1])
                if taille == 'w':
                    code = 'v = (uint32_t)(int32_t)(int16_t)%s; w = A[%d];' % (self.lire(src, taille), dst[1])
                return code + ' ' + self.flags_sub('w', 'v', 'l', vivants, cmp=True)
            code = self.avant(src, taille) + 'v = %s;' % self.lire(src, taille) + self.apres(src, taille)
            code += ' ' + self.avant(dst, taille) + 'w = %s;' % self.lire(dst, taille) + self.apres(dst, taille)
            return code + ' ' + self.flags_sub('w', 'v', taille, vivants, cmp=True)
        if base in ('add', 'addq', 'addi', 'adda', 'sub', 'subq', 'subi', 'suba'):
            src, dst = self.ops_instr(ins, taille)
            sous = base.startswith('sub')
            if base in ('addq', 'subq') and src[0] == 'imm':
                v = src[1] & 0xFF
                src = ('imm', v)
            if base in ('adda', 'suba') or dst[0] == 'areg':
                val = self.lire(src, taille) if src[0] != 'imm' else '0x%XU' % src[1]
                if taille == 'w' and src[0] != 'imm':
                    val = '(uint32_t)(int32_t)(int16_t)%s' % val
                elif src[0] == 'imm' and base in ('adda', 'suba') and taille == 'w':
                    val = '0x%XU' % (s16(src[1] & 0xFFFF) & 0xFFFFFFFF)
                return self.avant(src, taille) + 'A[%d] %s= %s;' % (dst[1], '-' if sous else '+', val) + self.apres(src, taille)
            code = self.avant(src, taille) + 'v = %s;' % self.lire(src, taille) + self.apres(src, taille)
            # destination lue puis écrite : pré/post une seule fois
            code += ' ' + self.avant(dst, taille) + 'w = %s;' % self.lire(dst, taille)
            code += ' r = (%s)(w %s v);' % (t(), '-' if sous else '+')
            code += ' ' + self.ecrire(dst, taille, 'r') + self.apres(dst, taille)
            return code + ' ' + (self.flags_sub('w', 'v', taille, vivants) if sous else self.flags_add('w', 'v', taille, vivants))
        if base == 'neg':
            (dst,) = self.ops_instr(ins, taille)
            code = self.avant(dst, taille) + 'v = %s; w = 0;' % self.lire(dst, taille)
            code += ' r = (%s)(w - v);' % t() + ' ' + self.ecrire(dst, taille, 'r') + self.apres(dst, taille)
            return code + ' ' + self.flags_sub('w', 'v', taille, vivants)
        if base in ('and', 'andi', 'or', 'ori', 'eor', 'eori'):
            src, dst = self.ops_instr(ins, taille)
            op = {'and': '&', 'or': '|', 'eor': '^'}[base.rstrip('i')]
            code = self.avant(src, taille) + 'v = %s;' % self.lire(src, taille) + self.apres(src, taille)
            code += ' ' + self.avant(dst, taille) + 'r = (%s)(%s %s v);' % (t(), self.lire(dst, taille), op)
            code += ' ' + self.ecrire(dst, taille, 'r') + self.apres(dst, taille)
            return code + ' ' + self.drapeaux_nz('r', taille, vivants)
        if base in ('lsl', 'lsr', 'asr', 'asl'):
            src, dst = self.ops_instr(ins, taille)
            assert dst[0] == 'dreg'
            n = src[1] if src[0] == 'imm' else None
            assert n is not None and 1 <= n <= 8, ins.texte
            bits = TYPES[taille][2]
            val = self.lire(dst, taille)
            if base in ('lsl', 'asl'):
                code = 'v = %s; r = (%s)(v << %d);' % (val, t(), n)
                carry = '(v >> %d) & 1' % (bits - n)
            elif base == 'lsr':
                code = 'v = %s; r = (%s)(v >> %d);' % (val, t(), n)
                carry = '(v >> %d) & 1' % (n - 1)
            else:
                code = 'v = %s; r = (%s)((%s)v >> %d);' % (val, t(), SIGNE[taille], n)
                carry = '(v >> %d) & 1' % (n - 1)
            code += ' ' + self.ecrire(dst, taille, 'r')
            fl = []
            if 'C' in vivants or 'X' in vivants:
                fl.append('fC = fX = %s;' % carry)
            if 'V' in vivants:
                fl.append('fV = 0;')   # asl : jamais utilisé par le pilote
            return code + ' ' + self.drapeaux_nz('r', taille, vivants, cv0=False) + ' ' + ' '.join(fl)
        if base == 'mulu':
            src, dst = self.ops_instr(ins, 'w')
            code = self.avant(src, 'w') + 'v = %s;' % self.lire(src, 'w') + self.apres(src, 'w')
            code += ' D[%d] = (uint32_t)(uint16_t)D[%d] * v;' % (dst[1], dst[1])
            return code + ' ' + self.drapeaux_nz('D[%d]' % dst[1], 'l', vivants)
        if base in ('divu', 'divs'):
            src, dst = self.ops_instr(ins, 'w')
            d = dst[1]
            code = 'v = %s;' % self.lire(src, 'w')
            if base == 'divu':
                code += ' if (v) { uint32_t q = D[%d] / v, m = D[%d] %% v; if (q <= 0xFFFF) { D[%d] = (m << 16) | q; %s } else { %s } }' % (
                    d, d, d, self.drapeaux_nz('q', 'w', vivants), 'fV = 1;' if 'V' in vivants else '')
            else:
                code += (' if (v) { int32_t q = (int32_t)D[%d] / (int16_t)v, m = (int32_t)D[%d] %% (int16_t)v; '
                         'if (q >= -32768 && q <= 32767) { D[%d] = ((uint32_t)(uint16_t)m << 16) | (uint16_t)q; %s } else { %s } }') % (
                    d, d, d, self.drapeaux_nz('q', 'w', vivants), 'fV = 1;' if 'V' in vivants else '')
            return code
        if base == 'swap':
            d = self.reg(o[0])[1]
            return 'D[%d] = (D[%d] << 16) | (D[%d] >> 16); ' % (d, d, d) + self.drapeaux_nz('D[%d]' % d, 'l', vivants)
        if base == 'ext':
            d = self.reg(o[0])[1]
            if taille == 'w':
                return 'D[%d] = (D[%d] & 0xFFFF0000U) | (uint16_t)(int16_t)(int8_t)D[%d]; ' % (d, d, d) + \
                    self.drapeaux_nz('D[%d]' % d, 'w', vivants)
            return 'D[%d] = (uint32_t)(int32_t)(int16_t)D[%d]; ' % (d, d) + self.drapeaux_nz('D[%d]' % d, 'l', vivants)
        if base == 'btst':
            src, dst = self.ops_instr(ins, 'b')
            n = src[1]
            if dst[0] == 'dreg':
                return ('fZ = !((D[%d] >> %d) & 1);' % (dst[1], n & 31)) if 'Z' in vivants else ';'
            return ('fZ = !((%s >> %d) & 1);' % (self.lire(dst, 'b'), n & 7)) if 'Z' in vivants else ';'
        if base == 'dbf':
            d = self.reg(o[0])[1]
            cible = int(o[1], 16)
            return 'v = (uint16_t)(D[%d] - 1); D[%d] = (D[%d] & 0xFFFF0000U) | v; if (v != 0xFFFF) goto %s;' % (d, d, d, A(cible, routine, ins))
        if base[0] == 'b' and base[1:] in COND:
            cible = int(o[0], 16)
            return 'if (%s) %s' % (COND[base[1:]], self.saut(cible, routine, ins))
        if base == 'bra':
            return self.saut(int(o[0], 16), routine, ins)
        if base == 'bsr':
            cible = int(o[0], 16)
            return self.appel(cible)
        if base == 'jsr':
            m = re.fullmatch(r'\(A([0-7])\)', o[0])
            return 'A[7] -= 4; p68_appel(A[%d]); A[7] += 4;' % int(m.group(1))
        if base == 'rts':
            return 'return;'
        if base in ('stop', 'rte'):
            return '/* %s : vecteur du 68000, jamais atteint */ return;' % ins.texte
        raise NotImplementedError('%X : %s' % (ins.adr, ins.texte))

    def appel(self, cible):
        if cible not in self.debuts:
            raise NotImplementedError('bsr vers %X : pas un début de routine' % cible)
        return 'A[7] -= 4; %s(); A[7] += 4;' % self.nom(cible)

    def nom(self, a):
        if a == TOUR:
            return 'p68_tour'
        return 'p68_%04X' % a

    def saut(self, cible, routine, ins):
        if cible in self.membres[routine]:
            return 'goto %s;' % self.adr_label(cible, routine, ins)
        if cible in self.debuts:   # saut vers une autre routine : appel terminal
            return '{ %s(); return; }' % self.nom(cible)
        raise NotImplementedError('%X : saut hors routine vers %X' % (ins.adr, cible))

    def adr_label(self, cible, routine, ins):
        assert cible in self.membres[routine], ('%X -> %X' % (ins.adr, cible))
        self.labels[routine.debut_vrai].add(cible)
        return 'L_%04X' % cible

    def flags_add(self, w, v, taille, viv):
        st, bits = SIGNE[taille], TYPES[taille][2]
        L = []
        if 'Z' in viv:
            L.append('fZ = r == 0;')
        if 'N' in viv:
            L.append('fN = (%s)r < 0;' % st)
        if 'C' in viv or 'X' in viv:
            L.append('fC = fX = (uint64_t)%s + %s > 0x%XU;' % (w, v, TYPES[taille][1]))
        if 'V' in viv:
            L.append('fV = (((%s ^ r) & (%s ^ r)) >> %d) & 1;' % (w, v, bits - 1))
        return ' '.join(L)

    def flags_sub(self, w, v, taille, viv, cmp=False):
        st, bits = SIGNE[taille], TYPES[taille][2]
        L = []
        res = '(%s)(%s - %s)' % (TYPES[taille][0], w, v)
        if 'Z' in viv:
            L.append('fZ = %s == 0;' % res)
        if 'N' in viv:
            L.append('fN = (%s)%s < 0;' % (st, res))
        if 'C' in viv or (not cmp and 'X' in viv):
            L.append(('fC = ' if cmp else 'fC = fX = ') + '(%s)%s > (%s)%s;' % (TYPES[taille][0], v, TYPES[taille][0], w))
        if 'V' in viv:
            L.append('fV = (((%s ^ %s) & (%s ^ %s)) >> %d) & 1;' % (w, v, w, res, bits - 1))
        return ' '.join(L)

    def movem(self, ins, taille):
        o = ins.ops
        if o[0].startswith('{'):
            regs, ea = o[0], o[1]
            vers_mem = True
        else:
            ea, regs = o[0], o[1]
            vers_mem = False
        noms = re.findall(r'[DA][0-7]|SP', regs)
        liste = sorted(((0 if r[0] == 'D' else 8) + (7 if r == 'SP' else int(r[1])) for r in noms))
        n = 4 if taille == 'l' else 2
        L = []
        if vers_mem:
            assert ea == '-(SP)', ins.texte
            for k in reversed(liste):   # prédécrément : A7..A0, D7..D0 ; D0 à l'adresse la plus basse
                r = ('D[%d]' if k < 8 else 'A[%d]') % (k & 7)
                L.append('A[7] -= %d; p68_ecrire%d(A[7], %s);' % (n, n * 8, r))
        else:
            assert ea == '(SP)+', ins.texte
            for k in liste:
                r = ('D[%d]' if k < 8 else 'A[%d]') % (k & 7)
                if n == 2:
                    L.append('%s = (uint32_t)(int32_t)(int16_t)p68_lire16(A[7]); A[7] += 2;' % r)
                else:
                    L.append('%s = p68_lire32(A[7]); A[7] += 4;' % r)
        return ' '.join(L)


COND = {'eq': 'fZ', 'ne': '!fZ', 'cs': 'fC', 'cc': '!fC', 'pl': '!fN', 'mi': 'fN', 'lt': '(fN != fV)', 'ge': '(fN == fV)',
        'gt': '(!fZ && fN == fV)', 'le': '(fZ || fN != fV)', 'hi': '(!fC && !fZ)', 'ls': '(fC || fZ)', 'vs': 'fV', 'vc': '!fV'}
LIT = {'eq': 'Z', 'ne': 'Z', 'cs': 'C', 'cc': 'C', 'pl': 'N', 'mi': 'N', 'lt': 'NV', 'ge': 'NV', 'gt': 'ZNV', 'le': 'ZNV',
       'hi': 'CZ', 'ls': 'CZ', 'vs': 'V', 'vc': 'V'}


def drapeaux_ecrits(ins):
    """Drapeaux posés par l'instruction (pour la vivacité)."""
    b = ins.mnem.split('.')[0]
    if b in ('bsr', 'jsr'):
        return 'NZVCX'   # l'appelée pose les drapeaux (son rts les rend vivants si un appelant les lit)
    if b in ('lea', 'movea', 'adda', 'suba', 'bra', 'rts', 'dbf', 'stop', 'rte') or b[0] == 'b' and b[1:] in COND:
        return ''
    if b in ('move',) and ('SR' in ins.ops):
        return ''
    if b in ('addq', 'subq') and len(ins.ops) == 2 and re.fullmatch(r'A[0-7]|SP', ins.ops[1]):
        return ''
    if b in ('move',) and len(ins.ops) == 2 and re.fullmatch(r'A[0-7]|SP', ins.ops[1]):
        return ''
    if b in ('cmp', 'cmpi', 'cmpa'):
        return 'NZVC'
    if b in ('add', 'addq', 'addi', 'sub', 'subq', 'subi', 'neg', 'lsl', 'lsr', 'asr', 'asl'):
        return 'NZVCX'
    if b == 'btst':
        return 'Z'
    if b == 'movem':
        return ''
    return 'NZVC'   # move, moveq, clr, tst, and, or, mulu, divu, swap, ext


def drapeaux_lus(ins):
    b = ins.mnem.split('.')[0]
    if b[0] == 'b' and b[1:] in COND:
        return LIT[b[1:]]
    return ''   # bsr / jsr / rts : vivacité entre routines (main)


class Routine:
    def __init__(self, nom, debut):
        self.nom, self.debut_vrai = nom, debut
        self.instrs = []


def main():
    listing, prog, sortie = sys.argv[1:4]
    binaire = open(prog, 'rb').read()
    global TOUR, FIN_TOUR, DEBUT_CODE, TABLES
    instrs, nom, tables = [], None, []
    for l in open(listing, encoding='utf-8', errors='replace'):
        l = l.rstrip('\n')
        if l.startswith('; constante '):   # pilote_son_routines.txt (autre disque : adresses reportées, routines_disque.py)
            p = l.split()[2:]
            if p[0] == 'TABLE':
                tables.append((int(p[1], 16), int(p[2])))
            else:
                globals()[p[0]] = int(p[1], 16)
            continue
        if l.startswith(';'):
            nom = l.split('----', 1)[1].strip()
            continue
        if not l.strip():
            continue
        a, b, t = l.split('\t')
        a = int(a, 16)
        assert binaire[a:a + len(b) // 2].hex().upper() == b.upper(), hex(a)
        instrs.append(Instr(a, bytes.fromhex(b), t, nom))
    if tables:
        TABLES = tables
    instrs = [i for i in instrs if i.adr >= DEBUT_CODE]
    instrs.sort(key=lambda i: i.adr)

    # Routines : début = première instruction sous l'en-tête FUN_xxxx / tC58_nn / t1AA0_nn (bloc séparé du même nom : même routine).
    routines = {}
    for i in instrs:
        nm = i.routine
        if nm not in routines:
            m = re.search(r'([0-9A-Fa-f]{4,8})$', nm)
            debut = int(m.group(1), 16) if nm.startswith('FUN_') else i.adr
            routines[nm] = Routine(nm, debut)
        routines[nm].instrs.append(i)
    # Découpe de la boucle : FUN_0000066A jusqu'à 0x0A86, puis p68_tour (0x0A86-0x0B62)
    boucle = routines['FUN_0000066a']
    tour = Routine('tour', TOUR)
    tour.instrs = [i for i in boucle.instrs if TOUR <= i.adr <= FIN_TOUR]
    boucle.instrs = [i for i in boucle.instrs if not TOUR <= i.adr <= FIN_TOUR]
    routines['tour'] = tour
    # Sauts vers une instruction rangée par Ghidra dans une autre routine (ex. 0x0DC8, atteint depuis tC58_02 mais placé dans
    # FUN_00000D4A) : nouvelle routine à cette adresse (copie des instructions qui suivent), le saut devient un appel terminal.
    while True:
        debuts = {r.debut_vrai for r in routines.values()}
        membres = {r.nom: {i.adr for i in r.instrs} for r in routines.values()}
        ajout = None
        for r in routines.values():
            for i in r.instrs:
                b = i.mnem.split('.')[0]
                if b in ('bra', 'dbf', 'bsr') or (b[0] == 'b' and b[1:] in COND):
                    c = int(i.ops[-1], 16)
                    if (b == 'bsr' or c not in membres[r.nom]) and c not in debuts:
                        ajout = c
                        break
            if ajout is not None:
                break
        if ajout is None:
            break
        hote = next(r for r in routines.values() if ajout in membres[r.nom])
        n = Routine('entrée %04X (dans %s)' % (ajout, hote.nom), ajout)
        n.instrs = [i for i in hote.instrs if i.adr >= ajout]
        routines[n.nom] = n
    liste = sorted(routines.values(), key=lambda r: r.debut_vrai)

    tr = Traducteur(instrs, binaire)
    tr.debuts = {r.debut_vrai for r in liste}
    tr.membres = {r: {i.adr for i in r.instrs} for r in liste}
    tr.labels = {r.debut_vrai: set() for r in liste}
    for r in liste:
        assert r.debut_vrai in tr.membres[r], (r.nom, hex(r.debut_vrai))

    # Vivacité des drapeaux : dans chaque routine, puis entre routines (drapeaux lus par un appelant après le retour = vivants au
    # rts de l'appelée ; saut terminal = ceux de la routine qui saute). Point fixe sur toutes les routines.
    cibles_jsr = []
    for t, n in TABLES:
        cibles_jsr += [struct.unpack('>H', binaire[t + 2 * k:t + 2 * k + 2])[0] for k in range(n)]
    sortie_routine = {r.debut_vrai: set() for r in liste}
    analyses = {}

    def analyser(r):
        ins = sorted(r.instrs, key=lambda i: i.adr)
        idx = {i.adr: k for k, i in enumerate(ins)}
        sortie_r = sortie_routine[r.debut_vrai]
        def succ(k):
            i = ins[k]
            b = i.mnem.split('.')[0]
            s = []
            suivant = ins[k + 1].adr if k + 1 < len(ins) and ins[k + 1].adr == i.adr + len(i.octets) else None
            if b in ('rts', 'stop', 'rte'):
                return []
            if b == 'bra':
                c = int(i.ops[0], 16)
                return [idx[c]] if c in idx else []
            if b[0] == 'b' and b[1:] in COND or b == 'dbf':
                c = int(i.ops[-1], 16)
                if c in idx:
                    s.append(idx[c])
            if i.adr == FIN_TOUR:
                return []
            if suivant is not None:
                s.append(idx[suivant])
            return s
        viv_s = [set() for _ in ins]
        viv_e = [set() for _ in ins]
        change = True
        while change:
            change = False
            for k in reversed(range(len(ins))):
                i = ins[k]
                b = i.mnem.split('.')[0]
                ss = succ(k)
                out = set()
                for x in ss:
                    out |= viv_e[x]
                if b == 'rts':
                    out |= sortie_r
                if b in ('bra',) and int(i.ops[0], 16) not in idx or (b[0] == 'b' and b[1:] in COND and int(i.ops[0], 16) not in idx):
                    out |= sortie_r   # saut terminal
                suivant = i.adr + len(i.octets)
                if not ss or (b[0] == 'b' and b[1:] in COND):
                    pass
                if b not in ('rts', 'bra', 'stop', 'rte') and i.adr != FIN_TOUR and suivant not in idx:
                    out |= sortie_r   # chute dans la routine suivante
                ent = (out - set(drapeaux_ecrits(i))) | set(drapeaux_lus(i))
                if out != viv_s[k] or ent != viv_e[k]:
                    viv_s[k], viv_e[k] = out, ent
                    change = True
        # appels et sauts terminaux : drapeaux vivants au retour de l'appelée
        appels = []
        for k, i in enumerate(ins):
            b = i.mnem.split('.')[0]
            if b == 'bsr':
                appels.append(([int(i.ops[0], 16)], viv_s[k]))
            elif b == 'jsr':
                appels.append((cibles_jsr, viv_s[k]))
            elif (b == 'bra' or (b[0] == 'b' and b[1:] in COND)) and int(i.ops[0], 16) not in idx:
                appels.append(([int(i.ops[0], 16)], sortie_r))
            elif b not in ('rts', 'bra', 'stop', 'rte') and i.adr != FIN_TOUR and i.adr + len(i.octets) not in idx:
                appels.append(([i.adr + len(i.octets)], sortie_r))
        return ins, viv_s, appels

    change = True
    while change:
        change = False
        for r in liste:
            ins, viv_s, appels = analyser(r)
            analyses[r.debut_vrai] = viv_s
            for cibles, viv in appels:
                for c in cibles:
                    if c in sortie_routine and not viv <= sortie_routine[c]:
                        sortie_routine[c] |= viv
                        change = True

    corps = {}
    for r in liste:
        ins = sorted(r.instrs, key=lambda i: i.adr)
        vivants_sortie = analyses[r.debut_vrai]
        lignes = []
        for k, i in enumerate(ins):
            c = tr.traduire(i, vivants_sortie[k], r)
            lignes.append((i.adr, '\t%s\t// %04X %s' % (c, i.adr, i.texte)))
            nxt = ins[k + 1].adr if k + 1 < len(ins) else None
            b = i.mnem.split('.')[0]
            termine = b in ('rts', 'bra', 'stop', 'rte') or i.adr == FIN_TOUR
            if not termine and nxt != i.adr + len(i.octets):
                # chute : dans la routine (bloc séparé) ou vers la routine suivante
                f = i.adr + len(i.octets)
                if r is boucle and f == TOUR:
                    lignes.append((None, '\treturn;   // la boucle du pilote commence ici : p68_tour (son7.c)'))
                elif f in tr.membres[r]:
                    lignes.append((None, '\tgoto %s;' % tr.adr_label(f, r, i)))
                elif f in tr.debuts:
                    lignes.append((None, '\t%s(); return;   // chute dans la routine suivante' % tr.nom(f)))
                else:
                    raise NotImplementedError('chute en %X' % f)
            if i.adr == FIN_TOUR:
                lignes[-1] = (i.adr, '\treturn;   // %04X %s : fin du tour (son7.c rappelle p68_tour)' % (i.adr, i.texte))
        corps[r.debut_vrai] = lignes

    L = ['// Généré par outils/son/m68k_traducteur.py depuis PROGRAM.451 (pilote son 68000 de Dark Savior) : ne pas modifier,',
         '// ne pas versionner (code du jeu). docs/son.md', '#include "son7.h"', '']
    for r in liste:
        L.append('void %s(void);' % tr.nom(r.debut_vrai))
    L.append('')
    for r in liste:
        a = r.debut_vrai
        L.append('void %s(void) {   // %s' % (tr.nom(a), r.nom))
        L.append('\tuint32_t v, w, r;')
        L.append('\t(void)v; (void)w; (void)r;')
        if a in tr.labels[a] and corps[a][0][0] == a:
            pass
        for adr, texte in corps[a]:
            if adr is not None and adr in tr.labels[a]:
                L.append('L_%04X:' % adr)
            L.append(texte)
        L.append('}')
        L.append('')
    # aiguillage des tables de sauts
    cibles = []
    for t, n in TABLES:
        for k in range(n):
            c = struct.unpack('>H', binaire[t + 2 * k:t + 2 * k + 2])[0]
            cibles.append(c)
    L.append('void p68_appel(uint32_t a) {   // jsr (An) : tables 0x0C58 (commandes) et 0x1AA0 (événements SMDV)')
    L.append('\tswitch (a & 0xFFFFFF) {')
    for c in sorted(set(cibles)):
        if c in tr.debuts:
            L.append('\tcase 0x%04X: %s(); return;' % (c, tr.nom(c)))
        else:
            L.append('\t// 0x%04X : pas une routine' % c)
    L.append('\tdefault: p68_inconnu(a); return;')
    L.append('\t}')
    L.append('}')
    L.append('')
    L.append('void p68_demarrer(void) {   // reset du 68000 : SP = 0x0007BFF0, PC = 0x242 (bra.w 0x66A)')
    L.append('\tA[7] = 0x0007BFF0U;')
    L.append('\tp68_066A();')
    L.append('}')
    texte = '\n'.join(L) + '\n'
    # écrit seulement si le contenu change : sinon make ne recompile pas pilote_son.c (date gardée)
    if not os.path.exists(sortie) or open(sortie, encoding='utf-8').read() != texte:
        open(sortie, 'w', encoding='utf-8', newline='\n').write(texte)
        print('%d routines, %d instructions -> %s' % (len(liste), len(instrs), sortie))
    else:
        print('pilote_son.c inchangé')


if __name__ == '__main__':
    main()
