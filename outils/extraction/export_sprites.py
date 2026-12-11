"""Exporte les images d'un personnage (fichier PROGRAM.1xx de sprites) au format DSS1 lu par la ROM DS.

Usage : python3 export_sprites.py <PROGRAM.108> <PROGRAM.002> <décalage de la palette dans 002 (hex)> <sortie.dss>

Format du fichier de sprites (vérifié sur la capture du pont, Garian = PROGRAM.108, palette en 002 + 0x13348) :
  chargé en RAM à 0x06031A48 ; l'objet de sprite (table 0x060DEF00, +0x60 = base 0x06031A50 = fichier + 8)
  table d'images à partir du fichier + 0x18, enregistrements de 12 octets (6 mots 16 bits, grand-boutiste) :
    w0 : position des pixels compressés = base + 4 * w0 (flux LZSS de lzss_sat.py)
    w1 : bit 15 = compressé, bits 0-14 = position du descripteur depuis la base
    w2 : ? (0 ou 0x126c, pas compris)
    w3 : taille VDP1 (largeur / 8 en haut, hauteur en bas)
    w4 : octets décompressés (largeur * hauteur / 2), 4 bits par pixel, gauche = poids fort
    w5 : 0
  descripteur : 4 x s16 ; [0] = décalage x du bord gauche du sprite par rapport au point de l'objet projeté,
    [3] = décalage y du bas du sprite (vers le bas de l'écran). Vérifié : Garian (398, 224, 301) se projette en
    (0, 29), son sprite occupe x -22..25 et y -43..37 sur la capture, soit -22 et 29 + 8.
Fichier DSS1 (petit-boutiste) : 'DSS1', u16 nb_images, u16 0, 16 x u16 palette RGB555,
  puis par image : u16 largeur, u16 hauteur, s16 dx, s16 bas, u32 offset des pixels, u32 octets ;
  les pixels (4 bits, 2 par octet, gauche = poids faible comme la DS) suivent, puis la table des séquences
  (u16 nb_pas, u16 boucle, u32 offset des pas : 8 octets chacune ; les pas sont des paires
  [image][durée]) ; le nombre de séquences est l'u16 à l'offset 6 de l'en-tête, l'offset de la table est le dernier u32 du fichier.
"""
import struct
import sys
import sys, os
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'commun'))
from lzss_sat import decompresser
from adresses import A   # adresses du disque choisi (DS_FAMILLE)

# Palette de Garian : PROGRAM.002 chargé en 0x0600C000 ; décalage donné pour le disque USA (0x13348 = 0x0601F348), reporté sur le
# disque choisi (Japon : 0x132C0)
BASE_002 = 0x0600C000
PALETTE_GARIAN = 0x0601F348

DEBUT_TABLE = 0x0C   # le jeu numérote les images à partir de cet enregistrement (image n = base + 4 + 12 n)
# Séquences d'animation (fin de l'en-tête du fichier de sprites, vérifié sur PROGRAM.108) : annuaire de 25 mots à
# 0x12C6 (décalage de chaque séquence depuis 0x12C6), puis des paires [image][durée] ; l'octet 0x9C termine une
# séquence qui boucle, un octet >= 0xE0 en fin de séquence la termine sans boucle (0xFC, 0xFB...) ; les
# numéros d'image vont jusqu'à 0x8B : les octets 0x80-0xDF sont des images, pas des codes de fin.
DEBUT_ANNUAIRE = 0x12C6
NB_SEQUENCES = 25


def lire_images(fichier):
    b = open(fichier, 'rb').read()
    images = []
    o = DEBUT_TABLE
    fin = len(b)          # la table s'arrête là où commencent les descripteurs (le plus petit pointeur de descripteur)
    while o + 12 <= fin:
        w0, w1, w2, w3, w4, w5 = struct.unpack('>6H', b[o:o + 12])
        if not w1 & 0x8000 or w3 == 0:
            break
        desc = (w1 & 0x7FFF) + 8
        fin = min(fin, desc)
        if desc + 8 > len(b):
            break
        dx, _, _, bas = struct.unpack('>4h', b[desc:desc + 8])
        largeur, hauteur = (w3 >> 8) * 8, w3 & 0xFF
        pix, _, ok = decompresser(b, w0 * 4 + 8, w4 + 64)
        images.append((largeur, hauteur, dx, bas, pix[:w4] if len(pix) >= w4 and w4 == largeur * hauteur // 2 else None))
        o += 12
    return images


def lire_sequences(b):
    ents = list(struct.unpack('>%dH' % NB_SEQUENCES, b[DEBUT_ANNUAIRE:DEBUT_ANNUAIRE + 2 * NB_SEQUENCES]))
    bornes = sorted(set(ents)) + [0x16E + 0x20]
    res = []
    for e in ents:
        fin = min(x for x in bornes if x > e)
        seg = b[DEBUT_ANNUAIRE + e:DEBUT_ANNUAIRE + fin]
        pas, boucle, i = [], False, 0
        while i < len(seg):
            if seg[i] == 0x9C or seg[i] >= 0xE0:
                boucle = seg[i] == 0x9C
                break
            if i + 1 >= len(seg):
                break
            pas.append((seg[i], seg[i + 1]))
            i += 2
        res.append((boucle, pas))
    return res


def main():
    fichier, f002, decalage, sortie = sys.argv[1:5]
    d = A(BASE_002 + int(decalage, 16)) - BASE_002
    pal = struct.unpack('>16H', open(f002, 'rb').read()[d:d + 32])
    pal = [w & 0x7FFF for w in pal]
    images = lire_images(fichier)
    corps = bytearray()
    entetes = bytearray()
    base = 8 + 32 + 16 * len(images)
    valides = 0
    for largeur, hauteur, dx, bas, pix in images:
        if pix is None:
            entetes += struct.pack('<HHhhII', 0, 0, 0, 0, 0, 0)
            continue
        valides += 1
        # la Saturn met le pixel de gauche dans les 4 bits hauts, la DS dans les bas
        # l'indice 15 est le « code de fin » du VDP1 (ECD actif, PMOD 0x0008) : jamais dessiné, comme l'indice 0.
        # La DS n'a qu'un indice transparent : le 15 devient 0 (sinon un contour cyan apparaît autour du sprite).
        conv = bytes((((0 if (p >> 4) == 15 else p >> 4)) | ((0 if (p & 15) == 15 else p & 15) << 4)) for p in pix)
        entetes += struct.pack('<HHhhII', largeur, hauteur, dx, bas, base + len(corps), len(conv))
        corps += conv
        corps += bytes(-len(corps) % 4)
    sequences = lire_sequences(open(fichier, 'rb').read())
    off_seq = 8 + 32 + len(entetes) + len(corps)
    table = bytearray()
    donnees_seq = bytearray()
    base_donnees = off_seq + 8 * len(sequences)
    for boucle, pas in sequences:
        table += struct.pack('<HHI', len(pas), 1 if boucle else 0, base_donnees + len(donnees_seq))
        for fr, du in pas:
            donnees_seq += struct.pack('BB', fr, du)
    with open(sortie, 'wb') as f:
        f.write(struct.pack('<4sHH', b'DSS1', len(images), len(sequences)) + struct.pack('<16H', *pal))
        f.write(entetes)
        f.write(corps)
        f.write(table)
        f.write(donnees_seq)
        f.write(struct.pack('<I', off_seq))   # dernier mot : offset de la table des séquences
    print(f'{valides} images valides sur {len(images)}, {(len(entetes) + len(corps)) // 1024} Ko')


if __name__ == '__main__':
    main()
