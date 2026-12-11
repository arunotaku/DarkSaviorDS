#!/usr/bin/env python3
"""Vidéo du jeu (PROGRAM.513, fichier FILM du disque) -> nitrofiles/video (appelé par ds/construire.sh). docs/video.md.

Les deux lecteurs du jeu (PROGRAM.512 : native 852, combat 081_02 / 081_11 ; PROGRAM.531 : native 1141, fin du Parallel V en
023_01_p5) ouvrent tous deux le fichier GFS 0x203 = PROGRAM.513 (0x0603093E / 0x06030C7A). FILM 1.09 : Cinepak 300 x 144,
trames de 20 / 600 s (30 i/s), son PCM 16 bits stéréo 22 050 Hz par blocs (moitié gauche puis moitié droite). Images
identiques sur les disques USA et Japon, son différent : pris sur le disque choisi.

Sortie :
- 513.vid : « VID1 », u16 largeur, u16 hauteur, u32 trames, u32 taille de la plus grosse trame ; puis par trame u32 taille,
  u32 instant (1/600 s), et les octets Cinepak tels quels (décodés par ds/source/video.c).
- 513.cda : son mono 22 050 Hz mu-law 8 bits, format du lecteur de piste CD (outils/son/exporter_cd.py, ds/source/son.c).

Usage : exporter_video.py PROGRAM.513 dossier_sortie
"""
import os
import struct
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'son'))
from exporter_cd import mulaw   # noqa: E402

SON = 0xFFFFFFFF   # 3e mot d'une entrée de la table STAB : bloc de son


def film(d):
    if d[:4] != b'FILM':
        raise SystemExit('pas un fichier FILM')
    entete, = struct.unpack('>I', d[4:8])
    o = 16
    if d[o:o + 4] != b'FDSC':
        raise SystemExit('FDSC absent')
    fourcc = d[o + 8:o + 12]
    h, w = struct.unpack('>II', d[o + 12:o + 20])
    canaux, bits = d[o + 21], d[o + 22]
    freq, = struct.unpack('>H', d[o + 24:o + 26])
    if fourcc != b'cvid' or bits != 16 or freq != 22050:
        raise SystemExit(f'format inattendu : {fourcc} {bits} bits {freq} Hz')
    o += struct.unpack('>I', d[o + 4:o + 8])[0]
    if d[o:o + 4] != b'STAB':
        raise SystemExit('STAB absent')
    n, = struct.unpack('>I', d[o + 12:o + 16])
    ents = [struct.unpack('>IIII', d[o + 16 + 16 * k:o + 32 + 16 * k]) for k in range(n)]
    return entete, w, h, canaux, ents


def main():
    src, sortie = sys.argv[1:3]
    d = open(src, 'rb').read()
    entete, w, h, canaux, ents = film(d)
    os.makedirs(sortie, exist_ok=True)
    trames, son, t = [], bytearray(), 0
    for off, taille, a, b in ents:
        bloc = d[entete + off:entete + off + taille]
        if a == SON:
            n = taille // 2
            s = struct.unpack(f'>{n}h', bloc[:2 * n])
            if canaux == 2:   # moitié gauche puis moitié droite
                m = n // 2
                son += bytes(mulaw((s[i] + s[m + i]) >> 1) for i in range(m))
            else:
                son += bytes(mulaw(x) for x in s)
        else:
            trames.append((t, bloc))
            t += b
    plus = max(len(b) for _, b in trames)
    with open(os.path.join(sortie, '513.vid'), 'wb') as f:
        f.write(b'VID1' + struct.pack('<HHII', w, h, len(trames), plus))
        for t, b in trames:
            f.write(struct.pack('<II', len(b), t) + b)
    with open(os.path.join(sortie, '513.cda'), 'wb') as f:
        f.write(b'CDA2' + struct.pack('<I', len(son)) + son)
    print(f'vidéo : {len(trames)} trames {w} x {h}, {t / 600:.1f} s ; son {len(son) / 22050:.1f} s ; '
          f'{(os.path.getsize(os.path.join(sortie, "513.vid")) + len(son)) / 1e6:.1f} Mo')


if __name__ == '__main__':
    main()
