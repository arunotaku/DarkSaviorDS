"""Interpréteur SH-2 complet (jeu d'instructions entier, sans cache), pour exécuter le code du disque hors de la DS.
Mémoire : RAM haute 0x06000000 et basse 0x00200000 (1 Mo chacune) ; le reste passe par lire_mat / ecrire_mat.
hooks : adresse -> fonction(cpu) ; si elle ne renvoie pas False, l'instruction à cette adresse n'est pas exécutée."""
import struct
M32 = 0xFFFFFFFF
def s8(x): x &= 0xFF; return x-256 if x & 0x80 else x
def s12(x): x &= 0xFFF; return x-4096 if x & 0x800 else x
def s16(x): x &= 0xFFFF; return x-65536 if x & 0x8000 else x
def s32(x): x &= M32; return x-(1<<32) if x & 0x80000000 else x

class CPU:
    def __init__(self):
        self.hi = bytearray(0x100000); self.lo = bytearray(0x100000)
        self.R = [0]*16; self.pc = 0; self.pr = 0; self.gbr = 0; self.vbr = 0
        self.T = 0; self.S = 0; self.Q = 0; self.M = 0; self.I = 15
        self.macl = 0; self.mach = 0
        self.hooks = {}; self.n = 0
    # mémoire
    def zone(self, a):
        a &= 0x07FFFFFF
        if 0x06000000 <= a < 0x06100000: return self.hi, a-0x06000000
        if 0x00200000 <= a < 0x00300000: return self.lo, a-0x00200000
        return None, a
    def lire_mat(self, a, t): return 0
    def ecrire_mat(self, a, v, t): pass
    def r8(self, a):
        z, o = self.zone(a)
        return z[o] if z is not None else self.lire_mat(a, 1) & 0xFF
    def r16(self, a):
        z, o = self.zone(a)
        return (z[o]<<8)|z[o+1] if z is not None else self.lire_mat(a, 2) & 0xFFFF
    def r32(self, a):
        z, o = self.zone(a)
        return struct.unpack_from('>I', z, o)[0] if z is not None else self.lire_mat(a, 4) & M32
    def w8(self, a, v):
        z, o = self.zone(a)
        if z is not None: z[o] = v & 0xFF
        else: self.ecrire_mat(a, v & 0xFF, 1)
    def w16(self, a, v):
        z, o = self.zone(a)
        if z is not None: z[o] = (v>>8)&0xFF; z[o+1] = v&0xFF
        else: self.ecrire_mat(a, v & 0xFFFF, 2)
    def w32(self, a, v):
        z, o = self.zone(a)
        if z is not None: struct.pack_into('>I', z, o, v & M32)
        else: self.ecrire_mat(a, v & M32, 4)
    def get_sr(self): return (self.M<<9)|(self.Q<<8)|(self.I<<4)|(self.S<<1)|self.T
    def set_sr(self, v): self.M=(v>>9)&1; self.Q=(v>>8)&1; self.I=(v>>4)&15; self.S=(v>>1)&1; self.T=v&1
    # appel d'une routine jusqu'à son retour
    def appeler(self, adr, max_pas=50_000_000, args=()):
        for i, a in enumerate(args): self.R[4+i] = a & M32
        SENT = 0x0FFFFFF0
        self.pr = SENT; self.pc = adr
        lim = self.n + max_pas
        while self.pc != SENT:
            self.pas()
            if self.n > lim: raise RuntimeError('trop long, pc=%08X' % self.pc)
        return self.R[0]
    def interruption(self, vecteur, niveau):
        R = self.R
        R[15] = (R[15]-4)&M32; self.w32(R[15], self.get_sr())
        R[15] = (R[15]-4)&M32; self.w32(R[15], self.pc)
        self.I = niveau
        self.pc = self.r32(self.vbr + vecteur*4)
    def pas(self):
        pc = self.pc
        h = self.hooks.get(pc)
        if h is not None and h(self) is not False:
            return
        self.n += 1
        op = self.r16(pc); self.pc = (pc+2)&M32
        self.ex(op, pc)
    def delai(self, pc, cible):
        op = self.r16(pc+2); self.pc = (pc+4)&M32
        self.ex(op, pc+2)
        self.pc = cible & M32
    def ex(self, op, pc):
        R = self.R; n = (op>>8)&15; m = (op>>4)&15; top = op>>12
        if top == 0:
            lo = op & 15
            if lo == 4: self.w8(R[n]+R[0], R[m]); return
            if lo == 5: self.w16(R[n]+R[0], R[m]); return
            if lo == 6: self.w32(R[n]+R[0], R[m]); return
            if lo == 7: self.macl = (R[n]*R[m]) & M32; return
            if lo == 12: R[n] = s8(self.r8(R[m]+R[0]))&M32; return
            if lo == 13: R[n] = s16(self.r16(R[m]+R[0]))&M32; return
            if lo == 14: R[n] = self.r32(R[m]+R[0]); return
            if lo == 15:   # mac.l
                a = s32(self.r32(R[n])); R[n]=(R[n]+4)&M32; b = s32(self.r32(R[m])); R[m]=(R[m]+4)&M32
                acc = s32(self.mach)<<32 | self.macl; acc += a*b
                if self.S: acc = max(-(1<<47), min((1<<47)-1, acc))
                acc &= (1<<64)-1; self.mach = acc>>32; self.macl = acc & M32; return
            x = op & 0xFF
            if x == 0x02: R[n] = self.get_sr(); return
            if x == 0x12: R[n] = self.gbr; return
            if x == 0x22: R[n] = self.vbr; return
            if x == 0x0A: R[n] = self.mach; return
            if x == 0x1A: R[n] = self.macl; return
            if x == 0x2A: R[n] = self.pr; return
            if x == 0x03: self.pr = (pc+4)&M32; self.delai(pc, pc+4+R[n]); return
            if x == 0x23: self.delai(pc, pc+4+R[n]); return
            if x == 0x29: R[n] = self.T; return
            if op == 0x0009: return
            if op == 0x000B: self.delai(pc, self.pr); return
            if op == 0x0008: self.T = 0; return
            if op == 0x0018: self.T = 1; return
            if op == 0x0028: self.macl = self.mach = 0; return
            if op == 0x0019: self.Q = self.M = self.T = 0; return
            if op == 0x0048: self.S = 0; return
            if op == 0x0058: self.S = 1; return
            if op == 0x002B:   # rte
                npc = self.r32(R[15]); R[15]=(R[15]+4)&M32
                sr = self.r32(R[15]); R[15]=(R[15]+4)&M32
                op2 = self.r16(pc+2); self.ex(op2, pc+2); self.set_sr(sr); self.pc = npc; return
            if op == 0x001B: return   # sleep
            raise NotImplementedError('%04X @%08X' % (op, pc))
        if top == 1: self.w32(R[n]+(op&15)*4, R[m]); return
        if top == 2:
            lo = op & 15
            if lo == 0: self.w8(R[n], R[m]); return
            if lo == 1: self.w16(R[n], R[m]); return
            if lo == 2: self.w32(R[n], R[m]); return
            if lo == 4: R[n]=(R[n]-1)&M32; self.w8(R[n], R[m]); return
            if lo == 5: R[n]=(R[n]-2)&M32; self.w16(R[n], R[m]); return
            if lo == 6: R[n]=(R[n]-4)&M32; self.w32(R[n], R[m]); return
            if lo == 7: self.Q = R[n]>>31; self.M = R[m]>>31; self.T = self.Q ^ self.M; return
            if lo == 8: self.T = int((R[n] & R[m]) == 0); return
            if lo == 9: R[n] &= R[m]; return
            if lo == 10: R[n] ^= R[m]; return
            if lo == 11: R[n] |= R[m]; return
            if lo == 12:
                x = R[n] ^ R[m]
                self.T = int(not((x&0xFF) and (x&0xFF00) and (x&0xFF0000) and (x&0xFF000000))); return
            if lo == 13: R[n] = ((R[m]<<16)|(R[n]>>16)) & M32; return
            if lo == 14: self.macl = (R[n]&0xFFFF)*(R[m]&0xFFFF); return
            if lo == 15: self.macl = (s16(R[n])*s16(R[m])) & M32; return
            raise NotImplementedError('%04X @%08X' % (op, pc))
        if top == 3:
            lo = op & 15; a = R[n]; b = R[m]
            if lo == 0: self.T = int(a == b); return
            if lo == 2: self.T = int(a >= b); return
            if lo == 3: self.T = int(s32(a) >= s32(b)); return
            if lo == 6: self.T = int(a > b); return
            if lo == 7: self.T = int(s32(a) > s32(b)); return
            if lo == 8: R[n] = (a-b)&M32; return
            if lo == 12: R[n] = (a+b)&M32; return
            if lo == 10: r = a-b-self.T; self.T = int(r < 0); R[n] = r & M32; return
            if lo == 14: r = a+b+self.T; self.T = r>>32; R[n] = r & M32; return
            if lo == 11: r = s32(a)-s32(b); self.T = int(r < -(1<<31) or r >= (1<<31)); R[n] = r&M32; return
            if lo == 15: r = s32(a)+s32(b); self.T = int(r < -(1<<31) or r >= (1<<31)); R[n] = r&M32; return
            if lo == 5: p = a*b; self.macl = p&M32; self.mach = (p>>32)&M32; return
            if lo == 13: p = (s32(a)*s32(b)) & ((1<<64)-1); self.macl = p&M32; self.mach = p>>32; return
            if lo == 4:   # div1
                oq = self.Q; self.Q = a>>31; rn = ((a<<1)|self.T) & M32
                if oq == self.M:
                    t0 = rn; rn = (rn-b)&M32; t1 = int(rn > t0)
                else:
                    t0 = rn; rn = (rn+b)&M32; t1 = int(rn < t0)
                if oq == 0:
                    if self.M == 0: self.Q = t1 if self.Q == 0 else int(t1 == 0)
                    else: self.Q = int(t1 == 0) if self.Q == 0 else t1
                else:
                    if self.M == 0: self.Q = t1 if self.Q == 0 else int(t1 == 0)
                    else: self.Q = int(t1 == 0) if self.Q == 0 else t1
                R[n] = rn; self.T = int(self.Q == self.M); return
            raise NotImplementedError('%04X @%08X' % (op, pc))
        if top == 4:
            x = op & 0xFF
            if x == 0x00 or x == 0x20: self.T = R[n]>>31; R[n] = (R[n]<<1)&M32; return
            if x == 0x01: self.T = R[n]&1; R[n] >>= 1; return
            if x == 0x21: self.T = R[n]&1; R[n] = (s32(R[n])>>1)&M32; return
            if x == 0x04: self.T = R[n]>>31; R[n] = ((R[n]<<1)|self.T)&M32; return
            if x == 0x05: self.T = R[n]&1; R[n] = (R[n]>>1)|(self.T<<31); return
            if x == 0x24: t = self.T; self.T = R[n]>>31; R[n] = ((R[n]<<1)|t)&M32; return
            if x == 0x25: t = self.T; self.T = R[n]&1; R[n] = (R[n]>>1)|(t<<31); return
            if x == 0x08: R[n] = (R[n]<<2)&M32; return
            if x == 0x09: R[n] >>= 2; return
            if x == 0x18: R[n] = (R[n]<<8)&M32; return
            if x == 0x19: R[n] >>= 8; return
            if x == 0x28: R[n] = (R[n]<<16)&M32; return
            if x == 0x29: R[n] >>= 16; return
            if x == 0x10: R[n] = (R[n]-1)&M32; self.T = int(R[n] == 0); return
            if x == 0x11: self.T = int(s32(R[n]) >= 0); return
            if x == 0x15: self.T = int(s32(R[n]) > 0); return
            if x == 0x0B: self.pr = (pc+4)&M32; self.delai(pc, R[n]); return
            if x == 0x2B: self.delai(pc, R[n]); return
            if x == 0x1B:   # tas.b
                v = self.r8(R[n]); self.T = int(v == 0); self.w8(R[n], v|0x80); return
            if x == 0x0E: self.set_sr(R[n]); return
            if x == 0x1E: self.gbr = R[n]; return
            if x == 0x2E: self.vbr = R[n]; return
            if x == 0x0A: self.mach = R[n]; return
            if x == 0x1A: self.macl = R[n]; return
            if x == 0x2A: self.pr = R[n]; return
            pre = lambda: (R.__setitem__(n, (R[n]-4)&M32), R[n])[1]
            if x == 0x03: self.w32(pre(), self.get_sr()); return
            if x == 0x13: self.w32(pre(), self.gbr); return
            if x == 0x23: self.w32(pre(), self.vbr); return
            if x == 0x02: self.w32(pre(), self.mach); return
            if x == 0x12: self.w32(pre(), self.macl); return
            if x == 0x22: self.w32(pre(), self.pr); return
            def post():
                v = self.r32(R[n]); R[n] = (R[n]+4)&M32; return v
            if x == 0x07: self.set_sr(post()); return
            if x == 0x17: self.gbr = post(); return
            if x == 0x27: self.vbr = post(); return
            if x == 0x06: self.mach = post(); return
            if x == 0x16: self.macl = post(); return
            if x == 0x26: self.pr = post(); return
            if op & 15 == 15:   # mac.w
                a = s16(self.r16(R[n])); R[n]=(R[n]+2)&M32; b = s16(self.r16(R[m])); R[m]=(R[m]+2)&M32
                if self.S:
                    v = s32(self.macl) + a*b; v = max(-(1<<31), min((1<<31)-1, v)); self.macl = v & M32
                else:
                    acc = (s32(self.mach)<<32 | self.macl) + a*b; acc &= (1<<64)-1
                    self.mach = acc>>32; self.macl = acc&M32
                return
            raise NotImplementedError('%04X @%08X' % (op, pc))
        if top == 5: R[n] = self.r32(R[m]+(op&15)*4); return
        if top == 6:
            lo = op & 15
            if lo == 0: R[n] = s8(self.r8(R[m]))&M32; return
            if lo == 1: R[n] = s16(self.r16(R[m]))&M32; return
            if lo == 2: R[n] = self.r32(R[m]); return
            if lo == 3: R[n] = R[m]; return
            if lo == 4: v = s8(self.r8(R[m]))&M32; R[m]=(R[m]+1)&M32; R[n] = v; return
            if lo == 5: v = s16(self.r16(R[m]))&M32; R[m]=(R[m]+2)&M32; R[n] = v; return
            if lo == 6: v = self.r32(R[m]); R[m]=(R[m]+4)&M32; R[n] = v; return
            if lo == 7: R[n] = (~R[m])&M32; return
            if lo == 8: v = R[m]; R[n] = (v&0xFFFF0000)|((v&0xFF)<<8)|((v>>8)&0xFF); return
            if lo == 9: v = R[m]; R[n] = ((v<<16)|(v>>16))&M32; return
            if lo == 10: r = -R[m]-self.T; self.T = int(r < 0); R[n] = r&M32; return
            if lo == 11: R[n] = (-R[m])&M32; return
            if lo == 12: R[n] = R[m]&0xFF; return
            if lo == 13: R[n] = R[m]&0xFFFF; return
            if lo == 14: R[n] = s8(R[m])&M32; return
            if lo == 15: R[n] = s16(R[m])&M32; return
        if top == 7: R[n] = (R[n]+s8(op))&M32; return
        if top == 8:
            d = op & 15; i8 = op & 0xFF
            if n == 0: self.w8(R[m]+d, R[0]); return
            if n == 1: self.w16(R[m]+d*2, R[0]); return
            if n == 4: R[0] = s8(self.r8(R[m]+d))&M32; return
            if n == 5: R[0] = s16(self.r16(R[m]+d*2))&M32; return
            if n == 8: self.T = int(R[0] == (s8(i8)&M32)); return
            c = (pc+4+s8(i8)*2)&M32
            if n == 9:
                if self.T: self.pc = c
                return
            if n == 11:
                if not self.T: self.pc = c
                return
            if n == 13:
                if self.T: self.delai(pc, c)
                return
            if n == 15:
                if not self.T: self.delai(pc, c)
                return
            raise NotImplementedError('%04X @%08X' % (op, pc))
        if top == 9: R[n] = s16(self.r16(pc+4+(op&0xFF)*2))&M32; return
        if top == 10: self.delai(pc, pc+4+s12(op)*2); return
        if top == 11: self.pr = (pc+4)&M32; self.delai(pc, pc+4+s12(op)*2); return
        if top == 12:
            x = n; d = op & 0xFF; g = self.gbr
            if x == 0: self.w8(g+d, R[0]); return
            if x == 1: self.w16(g+d*2, R[0]); return
            if x == 2: self.w32(g+d*4, R[0]); return
            if x == 3:   # trapa
                R[15]=(R[15]-4)&M32; self.w32(R[15], self.get_sr())
                R[15]=(R[15]-4)&M32; self.w32(R[15], pc+2)
                self.pc = self.r32(self.vbr+d*4); return
            if x == 4: R[0] = s8(self.r8(g+d))&M32; return
            if x == 5: R[0] = s16(self.r16(g+d*2))&M32; return
            if x == 6: R[0] = self.r32(g+d*4); return
            if x == 7: R[0] = ((pc+4)&~3)+d*4; return
            if x == 8: self.T = int((R[0]&d) == 0); return
            if x == 9: R[0] &= d; return
            if x == 10: R[0] ^= d; return
            if x == 11: R[0] |= d; return
            if x == 12: self.T = int((self.r8(g+R[0])&d) == 0); return
            if x == 13: self.w8(g+R[0], self.r8(g+R[0])&d); return
            if x == 14: self.w8(g+R[0], self.r8(g+R[0])^d); return
            if x == 15: self.w8(g+R[0], self.r8(g+R[0])|d); return
        if top == 13: R[n] = self.r32(((pc+4)&~3)+(op&0xFF)*4); return
        if top == 14: R[n] = s8(op)&M32; return
        raise NotImplementedError('%04X @%08X' % (op, pc))
