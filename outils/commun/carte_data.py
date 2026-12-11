"""Lecture d'un fichier carte de Dark Savior (PROGRAM.008-107) : textures, palettes, types, salles.

Format (données de la carte = fichier à partir de 0x40000, notées D) :
  0x00000-0x00800 : 512 descripteurs de textures [a][c] ; pixels 4 bits en (a & 0xFFFC)*8 - 0x7800,
                    largeur (((c>>6)&15)+1)*8, hauteur ((c&63)+1)*2 (CMDSIZE fait par 0x060191B8), palette (c>>10) | ((a&3)<<6).
  D+0 : mot0, mot1. A = D+4 ; B = A + 2*mot1 (un mot puis palettes de 32 octets, couleurs 1 à 15) ;
  C = A + 2*mot0 (table des types).
  A : une entrée de 3 mots par salle : [décor][acteurs][?], offsets en mots depuis A.
  Acteurs (objets posés, animés ou ramassables : paquet de cigarettes...) : 12 octets
  [type][x/4][y/4][z/4][drapeaux][?], fin 0xFFFF ; même table des types que le décor. Un type sans
  sommets (w0 = 0) est un personnage en sprites, pas encore traité. Drapeaux 0x4000 : acteur invisible
  (zone de passage, vérifié sur la capture MISSINGACTOR2 : aucune commande VDP1).
  Décor d'une salle : enregistrements de 8 octets [x/4][y/4][z/4][type], fin = 0xFFFF.
  C : 16 octets par type : w0 sommets (mots depuis C), w2 faces (mots depuis C), w3 extra (mots depuis C,
  0 = aucun), w5 coordonnées (octets depuis C).
  Sommets : deux listes [n][n x (ix, iy, iz) 16 bits] (maillage 1 puis 2). Ce sont des index x 12 dans les
  tables de coordonnées (le moteur précalcule 12 octets par valeur).
  Coordonnées : pour chaque maillage, trois listes [n][n octets signés] (X, puis Y, puis Z) ;
  coordonnée monde = position + 4 * valeur.
  Faces : [décalage 16 bits vers la 2e liste][faces de 8 octets : attr, s0 s1 s2 s3, drapeaux], la
  dernière face d'une liste a le bit 15 d'attr. attr & 0x1FF = texture, bits 10-11 = mode de tri Z
  (0 moyenne, 1 max, 2 min, 3 fond), bit 13 = face double (pas d'élimination de la face arrière).
  Indices à partir de 0 (le sommet 0 est l'origine). Les sommets s0, s1, s2, s3 vont dans les coins A, D, C, B
  de la commande VDP1 (texture : s0 = (0,0), s1 = (0,h), s2 = (w,h), s3 = (w,0)) ; pas de retournement
  (CMDCTRL fixe 0x1002). Les bits 14-15 des drapeaux et 6-7 de leur 1er octet choisissent l'ombrage Gouraud.
"""
import struct

D = 0x40000


class Carte:
    def __init__(self, path):
        self.chemin = path
        self.b = open(path, 'rb').read()
        mot0, mot1 = self.H(D), self.H(D + 2)
        self.A, self.B, self.C = D + 4, D + 4 + 2 * mot1, D + 4 + 2 * mot0
        self.nb_types = self.H(self.C) // 8
        self.nb_salles = self.H(self.A) // 3   # la table A commence par une entrée de 3 mots par salle

    def H(self, o):
        return struct.unpack('>H', self.b[o:o + 2])[0]

    def h(self, o):
        return struct.unpack('>h', self.b[o:o + 2])[0]

    # ------------------------------------------------------------ textures
    def texture(self, n):
        """(largeur, hauteur, palette, pixels 4 bits : une valeur 0-15 par pixel, ligne par ligne)."""
        a, c = struct.unpack('>HH', self.b[4 * n:4 * n + 4])
        w, h = (((c >> 6) & 15) + 1) * 8, ((c & 63) + 1) * 2   # comme 0x060191B8 (CMDSIZE)
        pal = (c >> 10) | ((a & 3) << 6)
        off = (a & 0xFFFC) * 8 - 0x7800
        raw = self.b[off:off + w * h // 2].ljust(w * h // 2, b'\0')
        px = [(raw[k // 2] >> (4 if k % 2 == 0 else 0)) & 15 for k in range(w * h)]
        return w, h, pal, px

    def palette(self, n):
        """16 couleurs RGB555 (la 0 est transparente)."""
        p = self.B + 2 + 32 * n
        return [0] + list(struct.unpack('>15H', self.b[p:p + 30]))

    # ------------------------------------------------------------ types et salles
    def type_(self, t):
        b, C = self.b, self.C
        r = struct.unpack('>8H', b[C + 16 * t:C + 16 * t + 16])
        v = C + 2 * r[0]
        listes = []
        for _ in range(2):
            n = self.H(v)
            listes.append([(self.h(v + 2 + 6 * i), self.h(v + 4 + 6 * i), self.h(v + 6 + 6 * i)) for i in range(n)])
            v += 2 + 6 * n
        if self.sommets_directs(t):
            # modèle direct (routine 0x06017518) : sommets en unités du jeu, sans table d'axes
            axes = None
        else:
            axes = self._axes(t, r)
        if axes is None:
            listes_faces = listes
        else:
            listes_faces = [[(ax[0][ix // 12], ax[1][iy // 12], ax[2][iz // 12]) for ix, iy, iz in lst]
                            for ax, lst in zip(axes, listes)]
        listes = listes_faces
        f = C + 2 * r[2] + 2
        faces = []
        for _ in range(2):
            lst = []
            while True:
                attr = self.H(f)
                lst.append((attr, tuple(b[f + 2:f + 6]), self.H(f + 6)))
                f += 8
                if attr & 0x8000:
                    break
            faces.append(lst)
        return listes, faces

    def _axes(self, t, r):
        b, C = self.b, self.C
        o = C + r[5] + (self._decalage_axes(t) if r[5] else 0)
        axes = []
        for _ in range(2):
            m = []
            for _ in range(3):
                n = b[o]
                m.append([x - 256 if x > 127 else x for x in b[o + 1:o + 1 + n]])
                o += 1 + n
            axes.append(m)
        return axes

    def _decalage_axes(self, t):
        """Décalage réel des axes : le mot 5 de l'entête de type déborde 16 bits (repart à 0) à partir d'un certain type."""
        if not hasattr(self, '_hi_axes'):
            self._hi_axes, hi, prev = [], 0, 0
            for k in range(self.nb_types):
                m5 = self.H(self.C + 16 * k + 10)
                if m5:
                    if m5 < prev:
                        hi += 0x10000
                    prev = m5
                self._hi_axes.append(hi)
        return self._hi_axes[t]

    def placements(self, salle):
        p = self.A + 2 * self.H(self.A + 6 * salle)
        res = []
        while self.H(p) != 0xFFFF:
            x, y, z = (self.h(p + 2 * i) for i in range(3))
            t = self.H(p + 6)
            res.append((x * 4, y * 4, z * 4, t))
            p += 8
        return res

    def acteurs(self, salle):
        p = self.A + 2 * self.H(self.A + 6 * salle + 2)
        res = []
        while self.H(p) != 0xFFFF:
            t, x, y, z, drapeaux = (self.H(p + 2 * i) for i in range(5))
            # type 0 : un vrai type, avec modèle si famille (drapeaux 0x0C00) non nulle, comme salle_ram.c (brique de 066_00) ; drapeaux 0x4000 : acteur invisible (zone de passage vers une autre salle, qui
            # réutilise un modèle : le jeu ne lui donne aucun maillage en RAM) ; type sans sommets : sprites
            if 0 <= t < self.nb_types and not drapeaux & 0x4000 and self.H(self.C + 16 * t) and (t or drapeaux & 0x0C00):  # t >= nb_types : pas de maillage (010_07)
                res.append((x * 4, y * 4, z * 4, t))
            p += 12
        return res

    def acteurs_bruts(self, salle):
        """Toutes les entrées d'acteurs de la salle (type 0 compris) : (type, x, y, z, drapeaux, mot 5),
        positions en unités du jeu. Contrairement à acteurs(), garde les invisibles et les sprites."""
        p = self.A + 2 * self.H(self.A + 6 * salle + 2)
        res = []
        while self.H(p) != 0xFFFF:
            t, x, y, z, drapeaux, m5 = (self.H(p + 2 * i) for i in range(6))
            if True:
                res.append((t, x * 4, y * 4, z * 4, drapeaux, m5))
            p += 12
        return res

    def sommets_directs(self, t):
        """Vrai si les sommets du type ne sont pas des index x 12 mais des coordonnées directes (boîte de personnage).
        [vérifié : 54 types, tous utilisés par des acteurs de famille 1 ; sens exact supposé]"""
        r = struct.unpack('>8H', self.b[self.C + 16 * t:self.C + 16 * t + 16])
        v = self.C + 2 * r[0]
        for _ in range(2):
            n = self.H(v)
            for i in range(n):
                if any(self.h(v + o + 6 * i) % 12 for o in (2, 4, 6)):
                    return True
            v += 2 + 6 * n
        return False

    def a_maillage(self, t):
        """Vrai si le type a un modèle 3D (indexé, ou direct : portes, plateformes, piliers) ; faux pour un type sans sommets."""
        return 0 <= t < self.nb_types and self.H(self.C + 16 * t) != 0

    def faces_type(self, t, maillage=1):
        """Faces d'un type en coordonnées locales (même format que faces_monde).
        Type direct : sommets en unités du jeu (facteur 1 au lieu de 4)."""
        listes, faces = self.type_(t)
        return self._faces(listes[maillage - 1], faces[maillage - 1], 0, 0, 0, 1 if self.sommets_directs(t) else 4)

    def indices_type(self, t, maillage=1):
        """Pour chaque face gardée par faces_type : ses 4 numéros de sommet dans la liste du maillage (même ordre)."""
        listes, faces = self.type_(t)
        n = len(listes[maillage - 1])
        return [idx for attr, idx, drap in faces[maillage - 1] if max(idx) < n]

    def faces_monde(self, salle, maillages=(1, 2), acteurs=True):
        """Liste de (texture, attr, drapeaux, 4 sommets monde (x, y, z))."""
        res = []
        # Décor : les deux maillages (vérifié face par face contre la liste VDP1 de 3 captures).
        # Acteurs : le 1er seulement ; le 2e est un autre état (porte de la cabine : une grande dalle).
        objets = [(o, maillages) for o in self.placements(salle)]
        if acteurs:
            objets += [(o, [m for m in maillages if m == 1]) for o in self.acteurs(salle)]
        for (px, py, pz, t), ms in objets:
            listes, faces = self.type_(t)
            for m in ms:
                res += self._faces(listes[m - 1], faces[m - 1], px, py, pz)
        return res

    @staticmethod
    def _faces(sommets, faces, px, py, pz, k=4):
        res = []
        if True:
            for attr, idx, drap in faces:
                if max(idx) >= len(sommets):
                    continue
                pts = [(px + k * sommets[i][0], py + k * sommets[i][1], pz + k * sommets[i][2]) for i in idx]
                res.append((attr & 0x1FF, attr, drap, pts))
        return res
