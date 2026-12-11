"""État de départ d'une nouvelle partie, produit par le code du jeu lui-même à partir du DISQUE (aucune capture).

Exécute le démarrage réel : PROGRAM.001 (0x0600209C) charge 002, 004, 005, 003, puis PROGRAM.002 initialise le jeu
(0x0600CAF8), le menu titre renvoie un choix (A(0x002FB0C2)), le jeu place l'arrivée (table 0x0600D684) et charge la
salle (0x0600DB80). On arrête quelques images après l'entrée dans la salle et on garde la RAM (traduction, VDP2).
L'état de départ de la DS est pris plus tôt, à l'entrée de l'init du jeu 0x0600CAF8 (fichiers chargés, matériel initialisé) :
la DS exécute elle-même l'init, le titre (son menu de slots) et l'entrée dans la salle (saturn_rt.c, docs/sauvegarde.md).

Remplacé par du haut niveau (le reste est le code du jeu) :
- lecture de fichier 0x06002EE8 (r4 = n° GFS = PROGRAM.n + 2, r5 = destination) : fichier du disque ;
- init du lecteur CD 0x06002D0C (GFS) : drapeau « prêt » 0x0600BDF4 seulement ;
- BIOS (vecteurs 0x06000200-0x060003FC) : enregistrement des interruptions, le reste vide ;
- SH-2 esclave (boucle 0x060021AA) : la tâche posée en 0x060FE1B8 est exécutée quand le maître l'attend ;
- VBlank (vecteurs SCU 0x40, 0x41) toutes les IMAGE instructions ; DMA SCU (copie + interruption de fin) ;
- matériel : SMPC libre, VDP1 « tracé fini », manette relâchée ; séquence d'ouverture (0x0600C2A0) et écran titre
  (module 506, appel 0x0600D342) non exécutés : le choix est écrit comme le ferait le module.

Choix du titre (A(0x002FB0C2) -> table 0x0600D684, 12 octets : salle globale, x, y, z, direction, drapeau) :
0 = prologue (salle globale 0xFE : PROGRAM.021 salle 3, scènes), 1 = départ jouable (0x0A : PROGRAM.042 salle 0,
Garian (124, 96, 64), direction 2), comme après le prologue. Salle globale -> carte : table 0x06020348 (8 octets).

Usage : python init_jeu.py [disque.bin] [dossier de sortie]   (défaut : jeu/Dark Savior (USA) (Track 1).bin du dossier partagé)
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sh2_cpu import CPU, M32

from chemins import RACINE, DISQUE_US as DISQUE_DEFAUT   # noqa: E402 (outils/commun/chemins.py)
from adresses import A   # noqa: E402 (adresses du disque choisi, DS_FAMILLE)
CHOIX_DEPART = 1          # départ jouable (PROGRAM.042 salle 0)
IMAGES_APRES_SALLE = 30   # images logiques jouées après le chargement de la salle


def ouvrir_disque(chemin):
    """Lecteur ISO 9660 autonome pour l'image brute (secteurs de 2352 octets, données en +16 ; 2048 si .iso)."""
    f = open(chemin, 'rb')
    taille = 2048 if chemin.lower().endswith('.iso') else 2352
    decal = 0 if taille == 2048 else 16

    def secteurs(lba, n):
        out = bytearray()
        for i in range(n):
            f.seek((lba + i) * taille + decal)
            out += f.read(2048)
        return out

    def dossier(lba, longueur):
        d = secteurs(lba, (longueur + 2047) // 2048)
        entrees, o = {}, 0
        while o < len(d):
            n = d[o]
            if n == 0:
                o = (o // 2048 + 1) * 2048
                continue
            nom = d[o + 33:o + 33 + d[o + 32]].decode('latin-1').split(';')[0]
            entrees[nom] = (int.from_bytes(d[o + 2:o + 6], 'little'), int.from_bytes(d[o + 10:o + 14], 'little'))
            o += n
        return entrees

    pvd = secteurs(16, 1)
    racine = dossier(int.from_bytes(pvd[158:162], 'little'), int.from_bytes(pvd[166:170], 'little'))
    jeu = dossier(*racine['D_SAVIOR'])

    def lire(n):
        lba, longueur = jeu['PROGRAM.%03d' % n]
        return bytes(secteurs(lba, (longueur + 2047) // 2048)[:longueur])
    lire.numeros = sorted(int(nom[8:]) for nom in jeu if nom.startswith('PROGRAM.'))   # fichiers PROGRAM.* du disque
    return lire


class Saturn(CPU):
    IMAGE = 400_000   # instructions entre deux VBlank (SH-2 à 28,6 MHz, 60 Hz)

    def __init__(self, lire_fichier, choix=CHOIX_DEPART):
        super().__init__()
        self.lire_fichier = lire_fichier
        self.choix = choix
        self.memmat = {}
        self.irq = {}
        self.lus = []
        self.prochaine = self.IMAGE
        self.images = 0
        self.dans_irq = False
        self.salle_chargee = None
        self.depart = None
        h = self.hooks
        h[A(0x06002EE8)] = Saturn.h_lire
        h[A(0x06002D0C)] = Saturn.h_gfs_init
        h[A(0x06012644)] = Saturn.h_esclave
        h[A(0x0600C2A0)] = lambda c: setattr(c, 'pc', c.pr)        # séquence d'ouverture
        h[A(0x0600D342)] = Saturn.h_titre
        h[A(0x0600DB80)] = Saturn.h_salle
        h[A(0x0600CAF8)] = Saturn.h_init_jeu
        for a in (A(0x06012598), A(0x06008D5C), A(0x0601260A)):          # attentes d'image
            h[a] = Saturn.h_attente
        for i in range(0x80):                                    # BIOS
            self.w32(0x06000200 + i * 4, 0x06000C00 + i * 2)
            h[0x06000C00 + i * 2] = (lambda v: (lambda c: c.h_bios(v)))(0x06000200 + i * 4)

    # --- démarrage ---
    def demarrer(self):
        """État laissé par 0BOOT.BIN (table 0x06010BCC) : PROGRAM.001 en 0x06002000, PROGRAM.006 en 0x00290000."""
        self.poser(0x06002000, self.lire_fichier(1))
        self.poser(0x00290000, self.lire_fichier(6))
        self.w16(A(0x06002022), 1)          # lecteur CD présent
        self.R[15] = 0x06002000
        self.pc = A(0x0600209C)

    def executer(self, max_images=3000):
        while True:
            self.pas()
            if self.salle_chargee is not None and self.images >= self.salle_chargee + IMAGES_APRES_SALLE:
                return
            if self.images > max_images:
                raise RuntimeError('pas de salle chargée après %d images (pc=%08X)' % (max_images, self.pc))

    def vdp2(self):
        """VDP2 laissé par le démarrage : VRAM 0x60000-0x7FFFF (caractères 0x3000+ et carte 0x7C000 : cadre du carnet, police...) et
        CRAM (4 Ko), en ordre Saturn. Gardé par la DS (saturn_rt.c) pour les écrans du système (carnet.c)."""
        d = bytearray(0x21000)
        for b, z in self.memmat.items():
            if 0x05E60000 <= b < 0x05E80000:
                d[b - 0x05E60000:b - 0x05E60000 + 0x10000] = z
            elif b == 0x05F00000:
                d[0x20000:0x21000] = z[:0x1000]
        return d

    def etat(self):
        """RAM haute et basse ; talons du BIOS effacés (aucun code du BIOS n'est dans la ROM)."""
        # Le choix 1 laisse 0x060FE688 à -1 (0x0600D474 : manette verrouillée). On le garde tel quel : c'est le verrou de cinématique
        # du jeu, levé par les scripts de la salle (docs/camera.md « Verrou manette »). Le forcer à 0 libérait Garian pendant l'intro.
        return self.sans_bios(self.hi), bytearray(self.lo)

    @staticmethod
    def sans_bios(hi):
        hi = bytearray(hi)
        hi[0x200:0x400] = bytes(0x200)
        hi[0xC00:0xD00] = bytes(0x100)
        return hi

    # --- mémoire ---
    def poser(self, adr, d):
        z, o = self.zone(adr)
        z[o:o + len(d)] = d

    def zmat(self, a):
        b = a & ~0xFFFF
        z = self.memmat.get(b)
        if z is None:
            z = self.memmat[b] = bytearray(0x10000)
        return z, a & 0xFFFF

    def lire_mat(self, a, t):
        a &= 0x07FFFFFF
        if a == 0x00100063:
            return 0                     # SMPC : SF libre
        if a == 0x05D00010:
            return 2                     # VDP1 EDSR : tracé fini
        z, o = self.zmat(a)
        return int.from_bytes(z[o:o + t], 'big')

    def ecrire_mat(self, a, v, t):
        a &= 0x07FFFFFF
        z, o = self.zmat(a)
        z[o:o + t] = v.to_bytes(t, 'big')
        if 0x05FE0000 <= a < 0x05FE0060:
            niv, reg = divmod(a - 0x05FE0000, 0x20)
            if reg == 0x10 and v & 0x101 == 0x101:
                self.dma_scu(niv)

    def dma_scu(self, niv):
        b = 0x05FE0000 + niv * 0x20
        src, dst, n = self.lire_mat(b, 4), self.lire_mat(b + 4, 4), self.lire_mat(b + 8, 4)
        if self.lire_mat(b + 0x14, 4) & 0x01000000:      # indirect : (n, dst, src), fin = bit 31 de src
            t = dst
            while True:
                n2, d2, s2 = self.r32(t), self.r32(t + 4), self.r32(t + 8)
                t += 12
                for i in range(n2):
                    self.w8(d2 + i, self.r8((s2 & 0x7FFFFFFF) + i))
                if s2 & 0x80000000:
                    break
        else:
            for i in range(n or 0x100000):
                self.w8(dst + i, self.r8(src + i))
        self.declencher((0x4B, 0x4A, 0x49)[niv])

    # --- interruptions ---
    def sous_routine(self, f, pile):
        sauv = (list(self.R), self.pc, self.pr, self.T, self.gbr, self.macl, self.mach, self.Q, self.M, self.dans_irq)
        self.dans_irq = True
        self.R[15] = pile
        self.appeler(f, 20_000_000)
        self.R[:], self.pc, self.pr, self.T, self.gbr, self.macl, self.mach, self.Q, self.M, self.dans_irq = sauv

    def declencher(self, v):
        f = self.irq.get(v)
        if f and not self.dans_irq:
            self.sous_routine(f, (self.R[15] - 0x40) & M32)

    def pas(self):
        if self.n >= self.prochaine and not self.dans_irq:
            self.prochaine = self.n + self.IMAGE
            self.images += 1
            for v in (0x40, 0x41):
                self.declencher(v)
        CPU.pas(self)

    # --- remplacements ---
    def h_bios(self, vec):
        R = self.R
        if vec == 0x06000300:            # SYS_SETSINT
            self.irq[R[4]] = R[5]
        R[0] = self.irq.get(R[4], 0) if vec == 0x06000304 else 0
        self.pc = self.pr

    def h_lire(self):
        d = self.lire_fichier(self.R[4] - 2)
        self.poser(self.R[5], d)
        self.lus.append((self.R[4] - 2, self.R[5], self.images))
        self.R[0] = len(d)
        self.pc = self.pr

    def h_gfs_init(self):
        self.w32(A(0x0600BDF4), 1)
        self.R[0] = 1
        self.pc = self.pr

    def h_esclave(self):
        f = self.r32(A(0x060FE1B8))
        if f:
            self.sous_routine(f, 0x06001E00)
            self.w32(A(0x060FE1B8), 0)
        return False

    def h_attente(self):
        if not self.dans_irq:
            self.n = max(self.n, self.prochaine)
        return False

    def h_titre(self):
        self.w8(A(0x002FB0C2), self.choix)
        self.pc = A(0x0600D34E)

    def h_init_jeu(self):
        if self.depart is None:          # état de départ de la DS : entrée de 0x0600CAF8 (après 0x0600C15E)
            self.depart = (self.sans_bios(self.hi), bytearray(self.lo))
        return False

    def h_salle(self):
        if self.salle_chargee is None:
            self.salle_chargee = self.images
        return False


def etat_initial(disque=DISQUE_DEFAUT, journal=print):
    return etat_initial_vdp2(disque, journal)[:2]


def etat_initial_vdp2(disque=DISQUE_DEFAUT, journal=print):
    """(hi, lo, vdp2) : RAM et VDP2 (Saturn.vdp2) après le démarrage."""
    s = Saturn(ouvrir_disque(disque))
    s.demarrer()
    s.executer()
    if journal:
        journal('init : %d images, %d instructions ; fichiers %s ; Garian (%d, %d, %d), carte %d' % (
            s.images, s.n, ' '.join('%03d' % f for f, _, _ in s.lus),
            s.r16(A(0x060DEF00)), s.r16(A(0x060DEF02)), s.r16(A(0x060DEF04)), s.r8(A(0x060FDC51)) + 8))
    return s.etat() + (s.vdp2(),)


def demarrage(disque=DISQUE_DEFAUT, journal=print):
    """(hi, lo, vdp2, depart) : comme etat_initial_vdp2, plus l'état (hi, lo) à l'entrée de l'init du jeu 0x0600CAF8."""
    s = Saturn(ouvrir_disque(disque))
    s.demarrer()
    s.executer()
    if journal:
        journal('init : %d images, %d instructions ; fichiers %s ; Garian (%d, %d, %d), carte %d' % (
            s.images, s.n, ' '.join('%03d' % f for f, _, _ in s.lus),
            s.r16(A(0x060DEF00)), s.r16(A(0x060DEF02)), s.r16(A(0x060DEF04)), s.r8(A(0x060FDC51)) + 8))
    assert s.depart, '0x0600CAF8 jamais atteinte'
    return s.etat() + (s.vdp2(), s.depart)


if __name__ == '__main__':
    disque = sys.argv[1] if len(sys.argv) > 1 else DISQUE_DEFAUT
    sortie = sys.argv[2] if len(sys.argv) > 2 else os.path.join(RACINE, 'ds', 'nitrofiles', 'saturn')
    hi, lo = etat_initial(disque)
    os.makedirs(sortie, exist_ok=True)
    open(os.path.join(sortie, 'hi.bin'), 'wb').write(hi)
    open(os.path.join(sortie, 'lo.bin'), 'wb').write(lo)
