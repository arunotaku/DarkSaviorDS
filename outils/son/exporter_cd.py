#!/usr/bin/env python3
"""Pistes audio du CD (Track 2) -> nitrofiles/cd + ds/include/cd_pistes.h (appelé par ds/construire.sh). docs/son.md « CD ».

Le jeu demande une piste par le service 0x0600321C (r4 = n°) : entrée r4 + 3 du dossier DS_CDDA du disque (CDDA.002 à CDDA.012),
lue de son FAD pendant taille / 2048 - 3 secteurs (0x0600BA5C), à 75 secteurs par seconde. Pistes 0-5 (CDDA.002-007) : narrations
de la légende des fresques (046_01-06), propres à la langue du disque ; 6-10 (CDDA.008-012) : musiques du générique 505 (piste
6 + rang du bit du Parallel) ; 11 (CDDA.013) : native 0 (commande 24 0B : 063_02, 052_01, 081_08). Tout est lu sur le disque choisi.

Usage : exporter_cd.py piste1(.bin 2352 ou .iso) disque_secours(.bin USA) dossier_sortie entete.h
  - durées et son : les 12 pistes, mono (moyenne gauche / droite : écart de 5 % mesuré), 22 050 Hz (moyenne de 2
    échantillons), mu-law 8 bits (G.711, décodé par l'ARM9, son.c ; IMA-ADPCM 4 bits écarté : 23,6 dB de rapport signal / bruit
    sur CDDA.004 USA, mu-law 37,3 dB). Fichier « CDA2 » : u32 magie, u32 échantillons, puis un octet par échantillon.
Sans piste 2 à côté de l'image choisie (ISO seule) : le disque de secours (USA) donne durées et son.
"""
import os
import re
import struct
import sys

NB_PISTES = 12   # r4 0-11 = CDDA.002 à CDDA.013

def mulaw(x):
    """G.711 mu-law d'un échantillon 16 bits signé (décodage : son.c, table de 256)."""
    signe = 0x80 if x < 0 else 0
    x = min(32635, -x if x < 0 else x) + 132
    exp = x.bit_length() - 8
    return ~(signe | exp << 4 | (x >> (exp + 3)) & 15) & 0xFF


def secteur_lecteur(chemin):
    taille = os.path.getsize(chemin)
    brut = taille % 2352 == 0 and not chemin.lower().endswith('.iso')
    f = open(chemin, 'rb')

    def lire(lba):
        f.seek(lba * 2352 + 16 if brut else lba * 2048)
        return f.read(2048)
    return lire, (taille // 2352 if brut else None)


def dossier_cdda(piste1):
    """[(lba, taille)] de CDDA.002 à CDDA.012 (dossier DS_CDDA de la racine ISO 9660)."""
    lire, _ = secteur_lecteur(piste1)
    pvd = lire(16)
    if pvd[1:6] != b'CD001':
        sys.exit(f'exporter_cd : pas d\'ISO 9660 dans {piste1}')

    def entrees(lba, taille):
        d = b''.join(lire(lba + i) for i in range((taille + 2047) // 2048))
        i = 0
        while i < len(d):
            n = d[i]
            if n == 0:
                i = (i // 2048 + 1) * 2048
                continue
            e = d[i:i + n]
            yield e[33:33 + e[32]].decode('latin-1').split(';')[0], struct.unpack('<I', e[2:6])[0], struct.unpack('<I', e[10:14])[0]
            i += n
    racine = pvd[156:190]
    for nom, lba, taille in entrees(struct.unpack('<I', racine[2:6])[0], struct.unpack('<I', racine[10:14])[0]):
        if nom == 'DS_CDDA':
            t = {n: (l, s) for n, l, s in entrees(lba, taille)}
            return [t[f'CDDA.{k + 2:03d}'] for k in range(NB_PISTES)]
    sys.exit(f'exporter_cd : dossier DS_CDDA absent de {piste1}')


def piste2_de(piste1):
    """Piste audio qui suit la piste 1 : 2e FILE du .cue qui nomme piste1, sinon même nom avec (Track 2)."""
    d, b = os.path.split(piste1)
    for c in sorted(os.listdir(d or '.')):
        if c.lower().endswith('.cue'):
            fichiers = re.findall(r'FILE\s+"([^"]+)"', open(os.path.join(d, c), encoding='latin-1').read())
            if len(fichiers) >= 2 and fichiers[0] == b:
                return os.path.join(d, fichiers[1])
    p = os.path.join(d, b.replace('(Track 1)', '(Track 2)'))
    return p if p != piste1 and os.path.exists(p) else None


def main():
    piste1, secours, sortie, entete = sys.argv[1:5]
    p2 = piste2_de(piste1) if piste1.lower().endswith('.bin') else None
    if not p2:
        piste1, p2 = secours, piste2_de(secours)
    pistes = dossier_cdda(piste1)
    _, n1 = secteur_lecteur(piste1)
    secteurs = [max(0, t // 2048 - 3) for _, t in pistes]
    os.makedirs(sortie, exist_ok=True)
    for f in os.listdir(sortie):
        if f.endswith('.cda'):
            os.remove(os.path.join(sortie, f))
    avec_son = []
    if p2 and n1:
        f2 = open(p2, 'rb')
        for k in range(NB_PISTES):
            lba, _ = pistes[k]
            f2.seek((lba - n1) * 2352)
            brut = f2.read(secteurs[k] * 2352)
            v = struct.unpack(f'<{len(brut) // 2}h', brut)
            mono = [(v[i] + v[i + 1] + v[i + 2] + v[i + 3]) >> 2 for i in range(0, len(v) - 3, 4)]   # 2 échantillons stéréo -> 1
            with open(os.path.join(sortie, f'{k:02d}.cda'), 'wb') as o:
                o.write(b'CDA2' + struct.pack('<I', len(mono)) + bytes(mulaw(x) for x in mono))
            avec_son.append(k)
    lignes = ['// Généré par outils/son/exporter_cd.py depuis le disque choisi. NE PAS ÉDITER. docs/son.md « CD »',
              '#ifndef CD_PISTES_H', '#define CD_PISTES_H', '', '#include <stdint.h>', '',
              f'// Disque : {os.path.basename(piste1)}',
              f'#define CD_PISTES {NB_PISTES}',
              '// Secteurs lus par piste (taille / 2048 - 3 du dossier DS_CDDA), 75 par seconde',
              'static const uint16_t cd_secteurs[CD_PISTES] = {' + ', '.join(map(str, secteurs)) + '};',
              '// Pistes jouées (nitro:/cd/NN.cda) : bit n = piste n',
              f'#define CD_AVEC_SON 0x{sum(1 << k for k in avec_son):03X}u', '', '#endif', '']
    open(entete, 'w', encoding='utf-8', newline='\n').write('\n'.join(lignes))
    print(f'CD : {os.path.basename(piste1)}, secteurs {secteurs}, son {avec_son}')


if __name__ == '__main__':
    main()
