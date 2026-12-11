"""Désassembleur 68000 du pilote son (PROGRAM.451) : refait le listing que m68k_traducteur.py traduit, depuis le fichier du
disque du joueur, sans Ghidra.

Usage : python m68k_desassembleur.py PROGRAM.451 pilote_son_routines.txt listing.txt

pilote_son_routines.txt : zones de code et débuts de routines (adresses relevées une fois avec Ghidra). Le texte des instructions
suit l'écriture de Ghidra (même listing, ligne pour ligne : adresse, octets, instruction ; en-têtes « ; ---- nom »), pour que
m68k_traducteur.py produise le même pilote_son.c. Seules les instructions et modes d'adressage du pilote sont connus : toute autre
instruction arrête le désassemblage avec un message.
"""
import struct
import sys


class Inconnu(Exception):
    pass


def hexa(v):
    return '-0x%x' % -v if v < 0 else '0x%x' % v


def s8(v):
    return v - 0x100 if v & 0x80 else v


def s16(v):
    return v - 0x10000 if v & 0x8000 else v


def s32(v):
    return v - 0x100000000 if v & 0x80000000 else v


TAILLES = {0: 'b', 1: 'w', 2: 'l'}
CONDITIONS = ['t', 'f', 'hi', 'ls', 'cc', 'cs', 'ne', 'eq', 'vc', 'vs', 'pl', 'mi', 'ge', 'lt', 'gt', 'le']


def dreg(n, t):
    return 'D%d' % n + ('' if t == 'l' else t)


def areg(n):
    return 'SP' if n == 7 else 'A%d' % n


class Desassembleur:
    def __init__(self, binaire, adr):
        self.b, self.debut, self.pc = binaire, adr, adr
        self.op = self.mot()

    def mot(self):
        v = struct.unpack_from('>H', self.b, self.pc)[0]
        self.pc += 2
        return v

    def long(self):
        v = struct.unpack_from('>I', self.b, self.pc)[0]
        self.pc += 4
        return v

    def index(self, ext, base):
        if ext & 0x0700:
            raise Inconnu('index : format étendu')
        r = ('A%d' % ((ext >> 12) & 7)) if ext & 0x8000 else 'D%d' % ((ext >> 12) & 7)
        return '%s,%s%s*0x1' % (base, r, 'w' if not ext & 0x0800 else '')

    def ea(self, mode, reg, t, lea=False):
        """Opérande effectif ; t = 'b' / 'w' / 'l' (taille de l'opération)."""
        if mode == 0:
            return dreg(reg, t)
        if mode == 1:
            return areg(reg)
        if mode == 2:
            return '(%s)' % areg(reg)
        if mode == 3:
            return '(%s)+' % areg(reg)
        if mode == 4:
            return '-(%s)' % areg(reg)
        if mode == 5:
            return '(%s,%s)' % (hexa(s16(self.mot())), areg(reg))
        if mode == 6:
            ext = self.mot()
            return '(%s)' % self.index(ext, '%s,%s' % (hexa(s8(ext & 0xFF)), areg(reg)))
        if reg == 0:
            v = self.mot()
            v = (v | 0xFFFF0000) if v & 0x8000 else v
            return ('(0x%x).w' if lea else '(0x%08x).w') % v
        if reg == 1:
            v = self.long()
            return ('(0x%x).l' if lea else '(0x%08x).l') % v
        if reg == 2:
            return '(%s,PC)' % hexa(s16(self.mot()))
        if reg == 3:
            a = self.pc
            ext = self.mot()
            return '(%s)' % self.index(ext, '0x%x,PC' % (a + s8(ext & 0xFF)))
        if reg == 4:
            if t == 'b':
                return '#' + hexa(s8(self.mot() & 0xFF))
            if t == 'w':
                return '#' + hexa(s16(self.mot()))
            return '#' + hexa(s32(self.long()))
        raise Inconnu('mode d\'adressage 7/%d' % reg)

    def cible(self, disp):
        return '0x%08x' % ((self.debut + 2 + disp) & 0xFFFFFFFF)

    def instruction(self):
        op = self.op
        h, mode, reg = op >> 12, (op >> 3) & 7, op & 7
        r9, om = (op >> 9) & 7, (op >> 6) & 7
        tt = (op >> 6) & 3
        if h == 0:
            if op & 0xFF00 == 0x0800 and mode == 0:
                return 'btst.l #%s,%s' % (hexa(self.mot() & 0xFF), dreg(reg, 'l'))
            noms = {0x00: 'ori', 0x02: 'andi', 0x04: 'subi', 0x06: 'addi', 0x0C: 'cmpi'}
            if op >> 8 in noms and tt != 3:
                t = TAILLES[tt]
                imm = self.ea(7, 4, t)
                return '%s.%s %s,%s' % (noms[op >> 8], t, imm, self.ea(mode, reg, t))
        if h in (1, 2, 3):
            t = {1: 'b', 3: 'w', 2: 'l'}[h]
            src = self.ea(mode, reg, t)
            if om == 1:
                return 'movea.%s %s,%s' % (t, src, areg(r9))
            return 'move.%s %s,%s' % (t, src, self.ea(om, r9, t))
        if h == 4:
            if op == 0x4E75:
                return 'rts'
            if op == 0x4E73:
                return 'rte'
            if op == 0x4E72:
                return 'stop #%s' % hexa(self.mot())
            if op == 0x46FC:
                return 'move #%s,SR' % hexa(self.mot())
            if op & 0xFFC0 == 0x4E80:
                return 'jsr %s' % self.ea(mode, reg, 'l')
            if op & 0xF1C0 == 0x41C0:
                return 'lea %s,%s' % (self.ea(mode, reg, 'l', lea=True), areg(r9))
            if op & 0xFFF8 == 0x4840:
                return 'swap %s' % dreg(reg, 'l')
            if op & 0xFFF8 == 0x4880:
                return 'ext.w %s' % dreg(reg, 'w')
            if op & 0xFFF8 == 0x48C0:
                return 'ext.l %s' % dreg(reg, 'l')
            if op & 0xFB80 == 0x4880 and mode in (3, 4):
                t = 'l' if op & 0x40 else 'w'
                masque = self.mot()
                # Liste dans l'ordre des bits ; écriture de Ghidra : une espace de plus après « { » si le bit 0 est nul.
                if mode == 4:   # -(An) : bit 0 = A7 ... bit 15 = D0 ; Dn avec la taille
                    regs = [(areg(7 - i) if i < 8 else dreg(15 - i, t)) for i in range(16) if masque >> i & 1]
                else:           # (An)+ : bit 0 = D0 ... bit 15 = A7 ; Dn sans la taille
                    regs = [('D%d' % i if i < 8 else areg(i - 8)) for i in range(16) if masque >> i & 1]
                liste = '{%s%s}' % ('' if masque & 1 else ' ', ''.join(' ' + x for x in regs))
                if mode == 4:
                    return 'movem.%s %s,%s' % (t, liste, self.ea(mode, reg, t))
                return 'movem.%s %s,%s' % (t, self.ea(mode, reg, t), liste)
            noms = {0x42: 'clr', 0x44: 'neg', 0x4A: 'tst'}
            if op >> 8 in noms and tt != 3:
                t = TAILLES[tt]
                return '%s.%s %s' % (noms[op >> 8], t, self.ea(mode, reg, t))
        if h == 5:
            if op & 0xF0F8 == 0x50C8:
                return 'db%s %s,%s' % (CONDITIONS[(op >> 8) & 15], dreg(reg, 'w'), self.cible(s16(self.mot())))
            if tt != 3:
                t = TAILLES[tt]
                return '%s.%s #0x%x,%s' % ('subq' if op & 0x100 else 'addq', t, r9 or 8, self.ea(mode, reg, t))
        if h == 6:
            c = (op >> 8) & 15
            nom = {0: 'bra', 1: 'bsr'}.get(c, 'b' + CONDITIONS[c])
            d = s8(op & 0xFF)
            if d == 0:
                return '%s.w %s' % (nom, self.cible(s16(self.mot())))
            return '%s.b %s' % (nom, self.cible(d))
        if h == 7 and not op & 0x100:
            return 'moveq %s,%s' % (hexa(s8(op & 0xFF)), dreg(r9, 'l'))
        if h in (8, 9, 0xB, 0xC, 0xD):
            nom = {8: 'or', 9: 'sub', 0xB: 'cmp', 0xC: 'and', 0xD: 'add'}[h]
            if om == 3 or om == 7:
                if h == 8:
                    return '%s.w %s,%s' % ('divu' if om == 3 else 'divs', self.ea(mode, reg, 'w'), dreg(r9, 'l'))
                if h == 0xC:
                    return '%s.w %s,%s' % ('mulu' if om == 3 else 'muls', self.ea(mode, reg, 'w'), dreg(r9, 'l'))
                t = 'w' if om == 3 else 'l'
                return '%sa.%s %s,%s' % (nom, t, self.ea(mode, reg, t), areg(r9))
            t = TAILLES[om & 3]
            if om < 3:
                return '%s.%s %s,%s' % (nom, t, self.ea(mode, reg, t), dreg(r9, t))
            if h != 0xB and mode >= 2:
                return '%s.%s %s,%s' % (nom, t, dreg(r9, t), self.ea(mode, reg, t))
        if h == 0xE and tt != 3:
            t = TAILLES[tt]
            nom = ['as', 'ls', 'rox', 'ro'][(op >> 3) & 3] + ('l' if op & 0x100 else 'r')
            if op & 0x20:
                return '%s.%s %s,%s' % (nom, t, dreg(r9, t), dreg(reg, t))
            return '%s.%s #0x%x,%s' % (nom, t, r9 or 8, dreg(reg, t))
        raise Inconnu('opcode %04X' % op)


def main():
    prog, table, sortie = sys.argv[1:4]
    b = open(prog, 'rb').read()
    zones, routines, constantes = [], {}, []
    for l in open(table, encoding='utf-8'):
        p = l.split()
        if not p or p[0].startswith('#'):
            continue
        if p[0] == 'code':
            zones.append((int(p[1], 16), int(p[2], 16)))
        elif p[0] == 'routine':
            routines[int(p[1], 16)] = p[2]
        elif p[0] == 'constante':   # lue par m68k_traducteur.py
            constantes.append('; constante ' + ' '.join(p[1:]))
    lignes = list(constantes)
    for debut, fin in zones:
        a = debut
        while a < fin:
            if a in routines:
                lignes.append('; ---- ' + routines.pop(a))
            d = Desassembleur(b, a)
            try:
                texte = d.instruction()
            except Inconnu as e:
                sys.exit('m68k_desassembleur : %X : %s (instruction non prévue : PROGRAM.451 différent ?)' % (a, e))
            lignes.append('%08x\t%s\t%s' % (a, b[a:d.pc].hex().upper(), texte))
            a = d.pc
        if a != fin:
            sys.exit('m68k_desassembleur : zone %X-%X : dernière instruction finit en %X' % (debut, fin, a))
    if routines:
        sys.exit('m68k_desassembleur : routines hors des zones de code : ' + ' '.join('%X' % a for a in routines))
    open(sortie, 'w', encoding='utf-8', newline='\n').write('\n'.join(lignes) + '\n')


if __name__ == '__main__':
    main()
