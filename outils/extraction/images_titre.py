"""Convertit les images fixes d'Aru (logos, écran titre DS) en fond DS en tuiles.
Usage : python3 images_titre.py <dossier images> <dossier sortie>
Entrée : PNG 256x192 (CLIMAX.png, SEGA.png, DS.png). Sortie : <nom>.img (minuscules), lu par ds/source/images.c.
Choix d'Aru : images fixes à la place des films Cinepak de 0BOOT.BIN (docs/titre.md).
Image 256x384 (GO.png, game over) : deux écrans superposés, haut puis bas. Sortie : <nom>_haut.fb (écran du haut,
15 bits directs 256x192, lu en VRAM B en mode FB1) et <nom>_bas.b8 (écran du bas : 256 couleurs u16 puis 256x192 indices, écrits dans
le bitmap BG3 de l'écran du bas), lus par ds/source/images.c (gameover_afficher).

Format .img (petit-boutiste) :
  "DSIM", u16 bpp (4 ou 8), u16 nombre de tuiles, u16 nombre de couleurs, u16 0
  palette : couleurs x u16 (BGR555 de la DS)
  carte   : 32 x 24 x u16 (n° de tuile, bit 10 = miroir horizontal, bit 11 = miroir vertical)
  tuiles  : 32 octets (4 bpp) ou 64 octets (8 bpp) chacune ; tuiles identiques (ou en miroir) gardées une fois.
Image en niveaux de gris : 4 bpp, 16 gris (noir et blanc des logos : 4 fois moins de place qu'en 8 bpp).
Sinon : 8 bpp, 256 couleurs (coupe médiane sur les couleurs 15 bits de la DS).
Python seul (pas de PIL : le python de msys2 qui construit la ROM ne l'a pas forcément).
"""
import os, struct, sys, zlib

L, H = 256, 192


def lire_png(chemin):
    d = open(chemin, 'rb').read()
    if d[:8] != b'\x89PNG\r\n\x1a\n':
        raise ValueError(chemin + ' : pas un PNG')
    p, idat, pal = 8, b'', None
    while p < len(d):
        n, t = struct.unpack('>I4s', d[p:p + 8])
        c = d[p + 8:p + 8 + n]
        if t == b'IHDR':
            w, h, prof, type_c, _, _, entrelace = struct.unpack('>IIBBBBB', c)
        elif t == b'PLTE':
            pal = [tuple(c[i:i + 3]) for i in range(0, n, 3)]
        elif t == b'IDAT':
            idat += c
        p += 12 + n
    if prof != 8 or entrelace or type_c not in (0, 2, 3, 4, 6):
        raise ValueError(chemin + ' : PNG non pris en charge (8 bits par canal, non entrelacé)')
    bpp = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}[type_c]
    brut = zlib.decompress(idat)
    ligne = w * bpp
    lignes, avant, q = [], bytearray(ligne), 0
    for y in range(h):
        f = brut[q]; cur = bytearray(brut[q + 1:q + 1 + ligne]); q += 1 + ligne
        for i in range(ligne):
            a = cur[i - bpp] if i >= bpp else 0
            b = avant[i]
            c = avant[i - bpp] if i >= bpp else 0
            if f == 1: cur[i] = (cur[i] + a) & 255
            elif f == 2: cur[i] = (cur[i] + b) & 255
            elif f == 3: cur[i] = (cur[i] + ((a + b) >> 1)) & 255
            elif f == 4:
                pa, pb, pc = abs(b - c), abs(a - c), abs(a + b - 2 * c)
                cur[i] = (cur[i] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        lignes.append(cur); avant = cur
    pix = []
    for cur in lignes:
        for x in range(w):
            v = cur[x * bpp:(x + 1) * bpp]
            if type_c == 0: pix.append((v[0],) * 3)
            elif type_c == 4: pix.append((v[0],) * 3)
            elif type_c == 3: pix.append(pal[v[0]])
            else: pix.append(tuple(v[:3]))   # alpha ignorée (images opaques)
    return w, h, pix


def coupe_mediane(couleurs, n):
    """couleurs : {(r,g,b) 5 bits: compte} -> liste de n couleurs au plus."""
    boites = [list(couleurs.items())]
    while len(boites) < n:
        boites.sort(key=lambda b: max(max(c[0][k] for c in b) - min(c[0][k] for c in b) for k in range(3)) if len(b) > 1 else -1)
        b = boites.pop()
        if len(b) < 2:
            boites.append(b); break
        k = max(range(3), key=lambda k: max(c[0][k] for c in b) - min(c[0][k] for c in b))
        b.sort(key=lambda c: c[0][k])
        total, s = sum(c[1] for c in b), 0
        for i, c in enumerate(b):
            s += c[1]
            if s * 2 >= total: break
        i = min(max(i, 0), len(b) - 2)
        boites += [b[:i + 1], b[i + 1:]]
    pal = []
    for b in boites:
        t = sum(c[1] for c in b)
        pal.append(tuple(round(sum(c[0][k] * c[1] for c in b) / t) for k in range(3)))
    return pal


def convertir(chemin):
    w, h, pix = lire_png(chemin)
    if (w, h) != (L, H):
        raise ValueError('%s : %dx%d au lieu de %dx%d' % (chemin, w, h, L, H))
    gris = all(r == g == b for r, g, b in pix)
    if gris:
        bpp = 4
        pal = [(round(i * 31 / 15),) * 3 for i in range(16)]
        idx = [round(r * 15 / 255) for r, g, b in pix]
    else:
        bpp = 8
        p5 = [(r >> 3, g >> 3, b >> 3) for r, g, b in pix]
        compte = {}
        for c in p5: compte[c] = compte.get(c, 0) + 1
        pal = sorted(compte) if len(compte) <= 256 else coupe_mediane(compte, 256)
        cache = {}
        def proche(c):
            if c not in cache:
                cache[c] = min(range(len(pal)), key=lambda i: sum((pal[i][k] - c[k]) ** 2 for k in range(3)))
            return cache[c]
        idx = [proche(c) for c in p5]
    tuiles, index, carte = [], {}, []
    for ty in range(H // 8):
        for tx in range(L // 8):
            t = tuple(tuple(idx[(ty * 8 + y) * L + tx * 8 + x] for x in range(8)) for y in range(8))
            variantes = [(t, 0), (tuple(r[::-1] for r in t), 0x400), (t[::-1], 0x800), (tuple(r[::-1] for r in t[::-1]), 0xC00)]
            for v, bits in variantes:
                if v in index:
                    carte.append(index[v] | bits); break
            else:
                index[t] = len(tuiles); carte.append(len(tuiles)); tuiles.append(t)
    sortie = bytearray(b'DSIM' + struct.pack('<HHHH', bpp, len(tuiles), len(pal), 0))
    for r, g, b in pal:
        sortie += struct.pack('<H', r | g << 5 | b << 10)
    sortie += struct.pack('<%dH' % len(carte), *carte)
    for t in tuiles:
        for ligne in t:
            if bpp == 4:
                sortie += bytes(ligne[x] | ligne[x + 1] << 4 for x in range(0, 8, 2))   # pixel de gauche dans les 4 bits bas
            else:
                sortie += bytes(ligne)
    return sortie, bpp, len(tuiles), len(pal)


def convertir_deux_ecrans(chemin):
    w, h, pix = lire_png(chemin)
    haut = bytearray()
    for r, g, b in pix[:L * H]:
        haut += struct.pack('<H', 0x8000 | (r >> 3) | (g >> 3) << 5 | (b >> 3) << 10)
    bas5 = [(r >> 3, g >> 3, b >> 3) for r, g, b in pix[L * H:]]
    compte = {}
    for c in bas5: compte[c] = compte.get(c, 0) + 1
    pal = sorted(compte) if len(compte) <= 256 else coupe_mediane(compte, 256)
    cache = {}
    def proche(c):
        if c not in cache:
            cache[c] = min(range(len(pal)), key=lambda i: sum((pal[i][k] - c[k]) ** 2 for k in range(3)))
        return cache[c]
    bas = bytearray()
    for r, g, b in pal:
        bas += struct.pack('<H', 0x8000 | r | g << 5 | b << 10)
    bas += bytes(512 - len(bas))
    bas += bytes(proche(c) for c in bas5)
    return bytes(haut), bytes(bas)


if __name__ == '__main__':
    src, dst = sys.argv[1], sys.argv[2]
    os.makedirs(dst, exist_ok=True)
    for n in sorted(os.listdir(src)):
        if n.lower().endswith('.png') and lire_png(os.path.join(src, n))[:2] == (L, 2 * H):
            haut, bas = convertir_deux_ecrans(os.path.join(src, n))
            base = os.path.splitext(n)[0].lower()
            open(os.path.join(dst, base + '_haut.fb'), 'wb').write(haut)
            open(os.path.join(dst, base + '_bas.b8'), 'wb').write(bas)
            print('%s : deux ecrans, %d + %d octets' % (base, len(haut), len(bas)))
        elif n.lower().endswith('.png'):
            data, bpp, nt, nc = convertir(os.path.join(src, n))
            nom = os.path.splitext(n)[0].lower() + '.img'
            open(os.path.join(dst, nom), 'wb').write(data)
            print('%s : %d bpp, %d tuiles, %d couleurs, %d octets' % (nom, bpp, nt, nc, len(data)))
