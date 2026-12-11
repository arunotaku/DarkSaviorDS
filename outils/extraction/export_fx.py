"""Exporte les images et palettes des FX VDP1 (ombre, flammes, étincelles, éclats, splash) de PROGRAM.007 -> fx.bin.

Usage : python3 export_fx.py <PROGRAM.007> <sortie.bin>
Images : flux LZSS à l'offset 8, 4 bits ; adresse VRAM VDP1 = 0x58000 + position dans le flux (vérifié octet par octet contre les
dumps Ymir FX1, FX2, FX4 : ombre 0x58000, éclat 0x58800, étincelle 0x5AE10, flammes 0x670C8-0x67598).
Palettes : table VDP1 0x7A000 (codes F400..) = PROGRAM.007 brut à partir de 0x7A64 (F40C = 0x7AC4, F404 = 0x7A84, F430 = 0x7BE4),
16 mots 16 bits gros-boutistes par code, pas de 8 octets entre codes.
Format fx.bin : 'FXB1', u32 LE octets d'images, u32 LE octets de palettes, images (ordre Saturn), palettes (octets du disque).
"""
import os
import struct
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'commun'))
from lzss_sat import decompresser

DEBUT_PALETTES = 0x7A64


def main():
    src, sortie = sys.argv[1:3]
    d = open(src, 'rb').read()
    pix = decompresser(d, 8, 1 << 20)[0]
    pal = d[DEBUT_PALETTES:]
    with open(sortie, 'wb') as f:
        f.write(b'FXB1' + struct.pack('<II', len(pix), len(pal)) + bytes(pix) + pal)
    print('fx : %d octets d\'images, %d de palettes' % (len(pix), len(pal)))


main()
