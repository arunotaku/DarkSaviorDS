"""Décompresseur LZSS des sprites de Dark Savior (routine SH-2 en 0x0601B870, vérifiée sur capture).

Flux : octet de drapeaux (bit de poids faible d'abord), 1 = octet littéral, 0 = référence sur 2 octets
[b0][b1] : distance = ((b1 >> 4) << 8) | b0 (0 = fin), longueur = (b1 & 15) + 3, copie depuis sortie - distance.
"""


def decompresser(src, debut=0, max_sortie=1 << 20):
    out = bytearray()
    i = debut
    n = len(src)
    while i < n and len(out) < max_sortie:
        flags = src[i]
        i += 1
        for _ in range(8):
            if i >= n:
                return bytes(out), i, False
            if flags & 1:
                out.append(src[i])
                i += 1
            else:
                if i + 1 >= n:
                    return bytes(out), i, False
                b0, b1 = src[i], src[i + 1]
                i += 2
                dist = ((b1 >> 4) << 8) | b0
                if dist == 0:
                    return bytes(out), i, True
                if dist > len(out):
                    return bytes(out), i, False
                for _ in range((b1 & 15) + 3):
                    out.append(out[-dist])
            flags >>= 1
    return bytes(out), i, False
