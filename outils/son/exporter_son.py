"""Banques d'instruments du son de Dark Savior converties pour la DS : nitro:/son/banque_NNN.bin (NNN = PROGRAM.484, 486-490).

Usage : python exporter_son.py dossier_disque dossier_sortie

Sur la Saturn, une banque (PROGRAM.484, 486-490) est lue en RAM son 0x42640 : 128 instruments de 0x30 octets (registres du slot
SCSP : format, SA, LSA, LEA, enveloppe, puis 12 hauteurs par demi-ton) suivis de ses échantillons ; la partie commune PROGRAM.494
(0x8000-0x42640) reste en place [vérifié : dump Ymir PONT_DU_BATEAU scsp-wram.bin]. Le SCSP lit les échantillons à l'adresse SA
de l'instrument (PCM 8 ou 16 bits signé, gros-boutiste).

Sortie, comme sur la Saturn (partie commune chargée une fois, banque réécrite sur place) :
- commune.bin : en-tête « DSC1 », table son_echantillon des échantillons de la partie commune (SA < 0x42640) utilisés par les
  instruments des 6 banques, puis leurs données ;
- banque_NNN.bin : en-tête « DSB2 », table des instruments telle quelle (le pilote la lit : son_partage.h), table son_echantillon
  des échantillons propres à la banque (SA >= 0x42640), puis leurs données (au plus SON_BANQUE_TAILLE octets).
Une entrée par SA / LSA / LEA / format distincts ; échantillons en ADPCM IMA de la DS (moitié de la taille du 8 bits). Pour la DS :
début de boucle aligné sur 8 échantillons (silence ajouté devant), boucle répétée jusqu'à une longueur multiple de 8 (hauteur
inchangée), boucle aller-retour (LPCTL 3) déroulée en boucle simple ; boucle longue raccourcie à un multiple de 8 avec un fondu
au raccord. Encodeur ADPCM en faisceau. Les fichiers contiennent des données du jeu : non versionnés.
docs/son.md
"""
import math
import os
import struct
import sys

BANQUES = [484, 486, 487, 488, 489, 490]
COMMUN = 494
BASE = 0x42640
BOUCLE_LONGUE = 512
BANQUE_TAILLE = 0xEBE0   # SON_BANQUE_TAILLE (son_partage.h) : part propre de la plus grosse banque (487), mesurée
ECH_MAX = 128            # SON_ECH_MAX

ETAPES = [7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118,
          130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166,
          1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845,
          8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767]
INDEX = [-1, -1, -1, -1, 2, 4, 6, 8]


# Écart décodé d'un quartet (0..7) à chaque index, et index suivant (décodeur GBATEK : diff = étape/8 + bits ; bornes -0x7FFF..0x7FFF).
_DIFF = [[(e >> 3) + (e >> 2 if q & 1 else 0) + (e >> 1 if q & 2 else 0) + (e if q & 4 else 0) for q in range(8)] for e in ETAPES]
_SUIV = [[max(0, min(88, i + INDEX[q])) for q in range(8)] for i in range(89)]
FAISCEAU = 16   # chemins gardés : bruit de l'ADPCM 18,6 -> 19,9 dB sur les 160 échantillons, 35 -> 5 sous 15 dB (mesuré)


def _glouton(d, e):
    q = 0
    if d >= e:
        q |= 4
        d -= e
    if d >= e >> 1:
        q |= 2
        d -= e >> 1
    if d >= e >> 2:
        q |= 1
    return q


def adpcm(ech):
    """ADPCM IMA de la DS. En-tête : 1er échantillon et l'index de départ qui code le mieux les 64 premiers. Quartets choisis par
    recherche en faisceau (FAISCEAU chemins ; par pas : le quartet glouton et ses deux voisins) sur l'erreur quadratique."""
    p0 = max(-0x7FFF, min(0x7FFF, ech[0])) if ech else 0
    i0, meilleur = 0, None
    for idx0 in range(89):
        pred, idx, err = p0, idx0, 0
        for x in ech[:64]:
            d = x - pred
            q = _glouton(-d if d < 0 else d, ETAPES[idx])
            pred = max(-0x7FFF, pred - _DIFF[idx][q]) if d < 0 else min(0x7FFF, pred + _DIFF[idx][q])
            idx = _SUIV[idx][q]
            err += (x - pred) ** 2
        if meilleur is None or err < meilleur:
            meilleur, i0 = err, idx0
    chemins = [(0, p0, i0, None)]   # (erreur, prédiction, index, quartets chaînés à l'envers)
    for x in ech:
        cand = {}
        for err, pred, idx, ch in chemins:
            d = x - pred
            neg = d < 0
            g = _glouton(-d if neg else d, ETAPES[idx])
            essais = [(q, neg) for q in {g, max(0, g - 1), min(7, g + 1)}]
            if g == 0:
                essais.append((0, not neg))
            for q, n in essais:
                p = max(-0x7FFF, pred - _DIFF[idx][q]) if n else min(0x7FFF, pred + _DIFF[idx][q])
                e = err + (x - p) ** 2
                k = (p, _SUIV[idx][q])
                if k not in cand or e < cand[k][0]:
                    cand[k] = (e, p, k[1], (q | 8 if n else q, ch))
        chemins = sorted(cand.values())[:FAISCEAU]
    nib = []
    ch = chemins[0][3]
    while ch:
        nib.append(ch[0])
        ch = ch[1]
    nib.reverse()
    sortie = bytearray(struct.pack('<hBB', p0, i0, 0))
    if len(nib) & 1:
        nib.append(0)
    for i in range(0, len(nib), 2):
        sortie.append(nib[i] | nib[i + 1] << 4)
    while len(sortie) & 3:
        sortie.append(0)
    return bytes(sortie)


def lire_echantillons(img, sa, pcm8, n):
    if pcm8:
        return [(b - 256 if b & 0x80 else b) << 8 for b in img[sa:sa + n]]
    return list(struct.unpack('>%dh' % n, img[sa:sa + 2 * n]))


# Sous-échantillonnage par 2 (accord d'Aru : « sans trop perdre en qualité ») : seulement les échantillons dont
# l'énergie au-dessus du quart de leur fréquence d'échantillonnage est sous SEUIL_SOUS_ECH (ce que la division retirerait), et
# sans boucle courte (période exacte gardée). Filtre demi-bande (sinc, fenêtre de Blackman, 31 points) avant la division.
SEUIL_SOUS_ECH = 0.005
_N = 31
_H = []
for _n in range(_N):
    _k = _n - _N // 2
    _s = 0.5 if _k == 0 else math.sin(math.pi * _k / 2) / (math.pi * _k)
    _H.append(_s * (0.42 - 0.5 * math.cos(2 * math.pi * _n / (_N - 1)) + 0.08 * math.cos(4 * math.pi * _n / (_N - 1))))
_H = [(_n - _N // 2, c / sum(_H)) for _n, c in enumerate(_H) if abs(c) > 1e-12]


def passe_bas(s):
    n = len(s)
    return [sum(c * s[i + d] for d, c in _H if 0 <= i + d < n) for i in range(n)]


def sous_echantillonner(s, boucle_courte):
    """(échantillons, diviseur log2)."""
    if boucle_courte or len(s) < 64:
        return s, 0
    m = sum(s) / len(s)
    y = passe_bas(s)
    e = sum((x - m) ** 2 for x in s) or 1
    if sum((a - b) ** 2 for a, b in zip(s, y)) / e >= SEUIL_SOUS_ECH:
        return s, 0
    return [max(-32768, min(32767, int(round(v)))) for v in y[::2]], 1


FONDU = 256   # échantillons du fondu au raccord d'une boucle raccourcie


def raccourcir_boucle(b, r):
    """Boucle raccourcie de r échantillons. Sans fondu, le raccord sautait (jusqu'à 85 fois l'écart médian du signal : clic à chaque
    tour). La fin glisse de b[i] vers b[i + r] : le dernier échantillon est celui d'origine, suivi de b[0] comme sur la Saturn."""
    if not r:
        return b
    n2 = len(b) - r
    f = min(FONDU, n2 // 2)
    sortie = b[:n2]
    for k in range(f):
        i = n2 - f + k
        w = (k + 1) / f
        sortie[i] = max(-32768, min(32767, int(round((1 - w) * b[i] + w * b[i + r]))))
    return sortie


def convertir(img, sa, pcm8, lpctl, lsa, lea):
    """Échantillons DS (int16), (pnt, len en mots, boucle) pour l'ADPCM, diviseur de fréquence (log2)."""
    s = lire_echantillons(img, sa, pcm8, lea + 1)
    boucle_courte = lpctl != 0 and lea > lsa and lea - lsa < BOUCLE_LONGUE
    s, div = sous_echantillonner(s, boucle_courte)
    lsa, lea = lsa >> div, lea >> div
    if lpctl == 0 or lea <= lsa:
        donnees = s[:max(lea, 1)]
        donnees += [0] * (-len(donnees) % 8)
        return donnees, 1, len(donnees) // 8, 0, div
    boucle = s[lsa:lea]
    if lpctl == 3 and len(boucle) > 2:   # aller-retour : LSA..LEA-1 puis LEA-2..LSA+1
        boucle = boucle + boucle[-2:0:-1]
    debut = s[:lsa]
    pad = -len(debut) % 8
    debut = [0] * pad + debut
    if len(boucle) >= BOUCLE_LONGUE >> div:   # boucle longue : 1 à 7 échantillons retirés à la fin (écart de période < 0,2 %)
        boucle = raccourcir_boucle(boucle, len(boucle) % 8)
    else:                              # boucle courte (forme d'onde) : répétée, période exacte
        boucle = boucle * (8 // math.gcd(len(boucle), 8))
    return debut + boucle, 1 + len(debut) // 8, len(boucle) // 8, 1, div


def echantillons(img, table):
    """(clé, sa, pcm8, lpctl, lsa, lea) des instruments de la table, dans l'ordre, sans doublon."""
    vus = set()
    for i in range(128):
        w = struct.unpack('>4H', table[i * 0x30:i * 0x30 + 8])
        r0 = (w[0] >> 8) << 4 | (w[0] & 0xF)   # registre 0 du slot tel que le pilote l'écrit (0x1748)
        sa = (r0 & 0xF) << 16 | w[1]
        pcm8, lpctl = (r0 >> 4) & 1, (r0 >> 5) & 3
        lsa, lea = w[2], w[3]
        if w[0] >> 12 or not 0x8000 <= sa < 0x80000 or lea == 0:
            continue   # entrée vide ou hors RAM son
        cle = (sa | pcm8 << 24 | lpctl << 25, lsa, lea)
        if cle in vus or sa + (lea + 1) * (1 if pcm8 else 2) > len(img):
            continue
        vus.add(cle)
        yield cle, sa, pcm8, lpctl, lsa, lea


def ecrire(chemin, magie, ech, donnees, table=b''):
    open(chemin, 'wb').write(magie + struct.pack('<III', len(ech), len(donnees), 0) + table + b''.join(ech) + bytes(donnees))


def exporter(disque, sortie):
    lire = lambda n: open(os.path.join(disque, 'PROGRAM.%03d' % n), 'rb').read()
    commun = lire(COMMUN)
    os.makedirs(sortie, exist_ok=True)
    c_vus, c_ech, c_donnees, c_sous = set(), [], bytearray(), 0
    propres_max = 0
    for n in BANQUES:
        banque = lire(n)
        img = bytearray(0x80000)
        img[0x8000:BASE] = commun[:BASE - 0x8000]
        img[BASE:BASE + len(banque)] = banque
        table = banque[:0x1800]
        ech, donnees, sous = [], bytearray(), 0
        for cle, sa, pcm8, lpctl, lsa, lea in echantillons(img, table):
            commune = sa < BASE
            if commune and cle in c_vus:
                continue   # déjà dans commune.bin
            if commune and sa + (lea + 1) * (1 if pcm8 else 2) > BASE:
                sys.exit('Échantillon commun 0x%X à cheval sur la banque : la partie commune ne serait pas la même pour toutes' % sa)
            s, pnt, ln, boucle, div = convertir(img, sa, pcm8, lpctl, lsa, lea)
            d = c_donnees if commune else donnees
            entree = struct.pack('<IHHIHHBBH', cle[0], lsa, lea, len(d), pnt, ln, boucle, div, 0)
            d += adpcm(s)
            if commune:
                c_vus.add(cle)
                c_ech.append(entree)
                c_sous += div
            else:
                ech.append(entree)
                sous += div
        f = os.path.join(sortie, 'banque_%03d.bin' % n)
        ecrire(f, b'DSB2', ech, donnees, table)
        print('PROGRAM.%03d : %d échantillons propres (%d sous-échantillonnés), %d octets ADPCM -> %s' % (n, len(ech), sous, len(donnees), f))
        if len(donnees) > BANQUE_TAILLE:
            sys.exit('PROGRAM.%03d : %d octets, plus que SON_BANQUE_TAILLE (%d)' % (n, len(donnees), BANQUE_TAILLE))
        propres_max = max(propres_max, len(ech))
    if len(c_ech) + propres_max > ECH_MAX:
        sys.exit('Plus de %d échantillons : %d communs + %d propres' % (ECH_MAX, len(c_ech), propres_max))
    f = os.path.join(sortie, 'commune.bin')
    ecrire(f, b'DSC1', c_ech, c_donnees)
    print('Partie commune : %d échantillons (%d sous-échantillonnés), %d octets ADPCM -> %s' % (len(c_ech), c_sous, len(c_donnees), f))


if __name__ == '__main__':
    exporter(sys.argv[1], sys.argv[2])
