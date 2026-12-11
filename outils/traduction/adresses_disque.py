"""Table d'adresses USA -> autre disque (Japon ; Europe ensuite) pour porter le code accroché aux adresses du disque USA.

1. Alignement de chaque fichier de code chargé à adresse fixe (001-006, titre 506, générique 505) : instructions comparées champs
   relatifs au PC masqués (littéraux, branchements) ; ancres = suites de 6 mots de 16 bits uniques dans les deux fichiers, gardées
   dans l'ordre (plus longue sous-suite croissante) ; entre deux ancres de même décalage, tout le morceau suit ce décalage ; entre
   deux décalages différents, chaque côté est prolongé tant que les instructions sont égales, le reste n'a pas d'équivalent.
2. Variables hors des fichiers (RAM haute 0x0602A000+, RAM basse 0x2D0000+...) : votes des littéraux 32 bits des morceaux alignés
   (valeur USA -> valeur de l'autre disque) ; une adresse sans vote prend le décalage de la variable votée juste en dessous
   (champ d'une structure, à 0x100 au plus) si celle juste au-dessus a le même.
3. Adresses à traduire : toutes les adresses Saturn écrites dans ds/ (hors fichiers générés : ceux d'un autre disque y mettraient
   ses adresses), dans les listes du générateur (outils/traduction), de l'init du jeu et du traducteur (outils/commun) et dans
   reglages/ : 0x... (6 à 8 chiffres), étiquettes L_<adresse> et routines f_<adresse> / m<n>_<adresse>.

Fichiers identiques dans les deux disques (modules des salles 440-449 / 497-504, Garian 108...) : adresses inchangées.
Usage : python adresses_disque.py jp|eu [dossier de l'autre disque (défaut extrait/disc_<famille>)] [sortie (défaut
        reglages/adresses_<famille>.txt)] [dossier du disque USA (défaut extrait/disc_us)]
Sortie : une ligne par adresse « zone usa autre méthode » ; rapport sur la sortie standard. docs/chantiers.md §5.
"""
import bisect
import collections
import os
import re
import sys

ICI = os.path.dirname(os.path.abspath(__file__))
RACINE = os.path.dirname(os.path.dirname(ICI))
sys.path.insert(0, os.path.join(RACINE, 'outils', 'commun'))
from chemins import EXTRAIT

# fichiers de code chargés à adresse fixe : n° -> adresse (generer_saturn_c.py, init_jeu.py)
FICHIERS = {1: 0x06002000, 2: 0x0600C000, 5: 0x06024000, 3: 0x0027A000, 4: 0x00292000, 6: 0x00290000,
            506: 0x06030000, 505: 0x06090000}
ZONE_MODULES_SALLE = (0x00260000, 0x0027A000)   # modules des salles (440-449, 497-504) : identiques USA / Japon (vérifié ici)
MODULES_SALLE = [440, 441, 442, 443, 444, 445, 446, 447, 448, 449, 497, 498, 499, 500, 501, 502, 503, 504]
K = 6   # mots par ancre


def ram(v):
    v &= 0x0FFFFFFF
    return 0x06000000 <= v < 0x06100000 or 0x00200000 <= v < 0x00300000


def masquer(d):
    """Mots de 16 bits, champs relatifs au PC à zéro : mov.w / mov.l @(disp,PC), mova, bra / bsr, bt / bf (/s)."""
    m = []
    for i in range(0, len(d) - 1, 2):
        op = (d[i] << 8) | d[i + 1]
        t = op >> 12
        if t in (0x9, 0xD, 0xC) and (t != 0xC or (op & 0xFF00) == 0xC700):
            op &= 0xFF00
        elif t in (0xA, 0xB):
            op &= 0xF000
        elif (op & 0xFF00) in (0x8900, 0x8B00, 0x8D00, 0x8F00):
            op &= 0xFF00
        m.append(op)
    return m


def plus_longue_croissante(paires):
    """Paires (i, j) triées par i : plus longue sous-suite où j croît aussi."""
    queues, prec, idx = [], [None] * len(paires), []
    for k, (_, j) in enumerate(paires):
        p = bisect.bisect_left(queues, j)
        if p == len(queues):
            queues.append(j)
            idx.append(k)
        else:
            queues[p] = j
            idx[p] = k
        prec[k] = idx[p - 1] if p else None
    out, k = [], idx[-1] if idx else None
    while k is not None:
        out.append(paires[k])
        k = prec[k]
    return out[::-1]


def aligner(a, b):
    """Décalage (en octets) de chaque mot de 16 bits de a dans b ; None : sans équivalent."""
    ma, mb = masquer(a), masquer(b)
    def grammes(m):
        c = collections.Counter(tuple(m[i:i + K]) for i in range(len(m) - K + 1))
        return {g for g, n in c.items() if n == 1 and len(set(g)) > 2}
    uniques = grammes(ma) & grammes(mb)
    pos_b = {tuple(mb[i:i + K]): i for i in range(len(mb) - K + 1) if tuple(mb[i:i + K]) in uniques}
    paires = [(i, pos_b[tuple(ma[i:i + K])]) for i in range(len(ma) - K + 1) if tuple(ma[i:i + K]) in uniques]
    ancres = plus_longue_croissante(paires)
    dec = [None] * len(ma)
    for i, j in ancres:
        for k in range(K):
            dec[i + k] = j - i
    # entre deux ancres
    for (i1, j1), (i2, j2) in zip(ancres, ancres[1:]):
        d1, d2 = j1 - i1, j2 - i2
        if d1 == d2:
            for i in range(i1, i2):
                dec[i] = d1
            continue
        i = i1 + K
        while i < i2 and 0 <= i + d1 < len(mb) and ma[i] == mb[i + d1]:
            dec[i] = d1
            i += 1
        g = i
        i = i2 - 1
        while i >= g and 0 <= i + d2 < len(mb) and ma[i] == mb[i + d2]:
            dec[i] = d2
            i -= 1
    # avant la première ancre / après la dernière : prolongées tant que les instructions sont égales
    if ancres:
        i0, j0 = ancres[0]
        i = i0 - 1
        while i >= 0 and 0 <= i + j0 - i0 < len(mb) and ma[i] == mb[i + j0 - i0]:
            dec[i] = j0 - i0
            i -= 1
        i1, j1 = ancres[-1]
        i = i1 + K
        while i < len(ma) and 0 <= i + j1 - i1 < len(mb) and ma[i] == mb[i + j1 - i1]:
            dec[i] = j1 - i1
            i += 1
    egal = [d is not None and ma[i] == mb[i + d] for i, d in enumerate(dec)]
    return [None if d is None else 2 * d for d in dec], egal, len(ancres)


HEX = re.compile(r'\b0x([0-9A-Fa-f]{6,8})[uU]?\b|\b(?:L|f|m\d*)_([0-9A-F]{8})\b')


def adresses_utilisees():
    """{adresse: {sources}} : adresses Saturn (RAM) écrites dans ds/, outils/traduction, outils/commun, reglages."""
    out = collections.defaultdict(set)
    ignores = re.compile(r'saturn_logique|reglages_\w+\.h|liens_salles\.h|modules_liste\.h|saturn_fdecl\.h|adresses_disque\.h'
                         r'|pilote_son\.c|[\\/]modules[\\/]m\d+\.c$')
    lieux = [os.path.join(RACINE, 'ds', d) for d in ('source', 'include', os.path.join('arm7', 'source'))]
    lieux += [os.path.join(RACINE, 'outils', d) for d in ('traduction', 'commun', 'extraction', 'verifier_salles')] +[os.path.join(RACINE, 'reglages')]
    for lieu in lieux:
        for f in sorted(os.listdir(lieu)):
            p = os.path.join(lieu, f)
            if not os.path.isfile(p) or ignores.search(p) or f == os.path.basename(__file__) or f.startswith('adresses') \
                    or not f.endswith(('.c', '.h', '.py', '.xml', '.txt', '.s')):
                continue
            texte = open(p, encoding='utf-8', errors='replace').read()
            nom = os.path.relpath(p, RACINE).replace('\\', '/')
            vals = [int(m.group(1) or m.group(2), 16) for m in HEX.finditer(texte)]
            if f == 'cibles_dynamiques.txt':
                vals = [int(l, 16) for l in texte.split() if re.fullmatch(r'[0-9a-fA-F]{6,8}', l)]
            for v in vals:
                v &= 0x0FFFFFFF
                if ram(v) and v >= 0x00200000 and not 0x06000000 <= v < 0x06002000:   # sans le BIOS
                    out[v].add(nom)
    return out


def main():
    if len(sys.argv) < 2 or sys.argv[1] not in ('jp', 'eu'):
        sys.exit(__doc__)
    famille = sys.argv[1]
    autre = (sys.argv[2] if len(sys.argv) > 2 else '') or os.path.join(EXTRAIT, 'disc_' + famille)
    sortie = (sys.argv[3] if len(sys.argv) > 3 else '') or os.path.join(RACINE, 'reglages', 'adresses_%s.txt' % famille)
    us_dir = (sys.argv[4] if len(sys.argv) > 4 else '') or os.path.join(EXTRAIT, 'disc_us')
    lire = lambda d, n: open(os.path.join(d, 'PROGRAM.%03d' % n), 'rb').read()
    for n in MODULES_SALLE:
        if lire(us_dir, n) != lire(autre, n):
            sys.exit('PROGRAM.%03d différent : modules des salles à aligner aussi' % n)

    zones = {}      # n -> (base, taille US, decalages, egal, taille autre)
    fichiers = {}   # n -> (octets USA, octets autre)
    votes = collections.defaultdict(collections.Counter)
    print('== Alignement ==')
    for n, base in FICHIERS.items():
        a, b = lire(us_dir, n), lire(autre, n)
        if a == b:
            dec, egal, na = [0] * (len(a) // 2), [True] * (len(a) // 2), 0
        else:
            dec, egal, na = aligner(a, b)
        zones[n] = (base, len(a), dec, egal, len(b))
        fichiers[n] = (a, b)
        couverts = sum(d is not None for d in dec)
        ds = collections.Counter(d for d in dec if d is not None)
        print('PROGRAM.%03d (%08X, %d o -> %d o) : %d ancres, %.1f %% aligné, décalages %s' % (
            n, base, len(a), len(b), na, 100.0 * couverts / max(1, len(dec)),
            ', '.join('%+d' % d for d, _ in ds.most_common(6))))
        for i in range(0, len(a) - 3, 4):
            d = dec[i // 2]
            if d is None or dec[i // 2 + 1] != d or not 0 <= i + d <= len(b) - 4:
                continue
            vu = int.from_bytes(a[i:i + 4], 'big') & 0x0FFFFFFF
            vj = int.from_bytes(b[i + d:i + d + 4], 'big') & 0x0FFFFFFF
            if ram(vu) and ram(vj):
                votes[vu][vj] += 1
        # littéraux lus par une instruction alignée (mov.l @(d,PC) : valeur de la réserve de littéraux, même si la réserve n'est
        # pas alignée) ; mova : adresse de la table désignée
        for i in range(0, len(a) - 1, 2):
            d = dec[i // 2]
            if d is None or not egal[i // 2] or not 0 <= i + d <= len(b) - 2:
                continue
            o, oj = int.from_bytes(a[i:i + 2], 'big'), int.from_bytes(b[i + d:i + d + 2], 'big')
            if o >> 12 == 0xD or o >> 8 == 0xC7:
                la = ((base + i) & ~3) + 4 + (o & 0xFF) * 4
                lj = ((base + i + d) & ~3) + 4 + (oj & 0xFF) * 4
                if o >> 8 == 0xC7:
                    votes[la & 0x0FFFFFFF][lj & 0x0FFFFFFF] += 1
                elif la - base + 4 <= len(a) and lj - base + 4 <= len(b):
                    vu = int.from_bytes(a[la - base:la - base + 4], 'big') & 0x0FFFFFFF
                    vj = int.from_bytes(b[lj - base:lj - base + 4], 'big') & 0x0FFFFFFF
                    if ram(vu) and ram(vj):
                        votes[vu][vj] += 1

    def dans_fichier(v):
        for n, (base, t, dec, egal, tb) in zones.items():
            if base <= v < base + t:
                return n
        return None

    def fin_fichier(v):   # fin d'un fichier (borne de plage) : fin du fichier de l'autre disque
        for n, (base, t, dec, egal, tb) in zones.items():
            if v == base + t:
                return n, base + tb
        return None

    vars_votees = sorted(v for v in votes if dans_fichier(v) is None)

    def vote(v):   # (valeur, nombre) du littéral le plus vu, s'il l'emporte nettement
        if v not in votes:
            return None
        (vj, c), *reste = votes[v].most_common(2)
        return (vj, c) if not reste or c >= 2 * reste[0][1] else None

    conflits = []

    def code(v):   # adresse dans un fichier de code alignée : adresse dans l'autre disque, sinon None
        n = dans_fichier(v)
        if n is None:
            return None
        base, t, dec, egal, tb = zones[n]
        k = (v - base) // 2
        return v + dec[k] if k < len(dec) and dec[k] is not None else None

    def table(n, v):   # table de pointeurs du code (sauts...) : mêmes pointeurs traduits, cherchés dans l'autre fichier
        base, t, dec, egal, tb = zones[n]
        a, b = fichiers[n]
        o = (v - base) & ~3
        mots = [int.from_bytes(a[o + 4 * i:o + 4 * i + 4], 'big') for i in range(8) if o + 4 * i + 4 <= len(a)]
        trad = [code(m & 0x0FFFFFFF) for m in mots]
        if len(trad) < 4 or None in trad[:4] or trad[:4] == [m & 0x0FFFFFFF for m in mots[:4]]:
            return None
        motif = b''.join(((m & 0xF0000000) | x).to_bytes(4, 'big') for m, x in zip(mots[:4], trad[:4]))
        i = b.find(motif)
        if i < 0 or b.find(motif, i + 1) >= 0:
            return None
        return base + i + (v - base - o)

    def voisins(n, v):   # entre deux mots alignés proches (0x100 au plus) de même décalage
        base, t, dec, egal, tb = zones[n]
        k = (v - base) // 2
        g = next((d for d in (dec[i] for i in range(k - 1, max(-1, k - 0x81), -1)) if d is not None), None)
        h = next((d for d in (dec[i] for i in range(k + 1, min(len(dec), k + 0x81))) if d is not None), None)
        return v + g if g is not None and g == h else None

    def traduire(v):
        n = dans_fichier(v)
        vt = vote(v)
        if n is not None:
            base, t, dec, egal, tb = zones[n]
            if v == base:
                return '%03d' % n, v, 'début du fichier'
            k = min((v - base) // 2, len(dec) - 1)
            if dec[k] is not None:
                a = fichiers[n][0]
                vide = not any(a[v - base:v - base + 8])   # zone de zéros (variables) : l'alignement n'y prouve rien
                if vt and vt[0] != v + dec[k] and vt[1] >= 2 and (vide or not egal[k]):   # le code la désigne ailleurs : variable
                    conflits.append((v, v + dec[k], vt))
                    return '%03d' % n, vt[0], 'littéral x%d' % vt[1]
                return '%03d' % n, v + dec[k], 'code' if egal[k] else 'morceau'
            if vt:   # adresse fixe ou table : littéraux du code
                return '%03d' % n, vt[0], 'littéral x%d' % vt[1]
            if table(n, v) is not None:
                return '%03d' % n, table(n, v), 'table de pointeurs'
            if voisins(n, v) is not None:
                return '%03d' % n, voisins(n, v), 'entre voisins'
            return '%03d' % n, None, 'sans équivalent'
        if v == 0x002FFFFF:
            return 'var', v, 'fin de la RAM basse'
        if ZONE_MODULES_SALLE[0] <= v < ZONE_MODULES_SALLE[1]:
            return 'salle', v, 'identique'
        if vt:
            return 'var', vt[0], 'littéral x%d' % vt[1]
        if fin_fichier(v):
            return '%03d' % fin_fichier(v)[0], fin_fichier(v)[1], 'fin du fichier'
        # champ d'une structure : variables votées juste en dessous et juste au-dessus (0x200 au plus) de même décalage ;
        # sinon décalage des variables votées à 0x200 au plus, s'il est celui d'au moins 3 d'entre elles et des trois quarts (une
        # valeur isolée sans rapport ne compte pas)
        k = bisect.bisect_right(vars_votees, v)
        dessous = vars_votees[k - 1] if k else None
        dessus = vars_votees[k] if k < len(vars_votees) else None
        d1 = vote(dessous)[0] - dessous if dessous is not None and vote(dessous) else None
        d2 = vote(dessus)[0] - dessus if dessus is not None and vote(dessus) else None
        if d1 is not None and d1 == d2 and v - dessous <= 0x200 and dessus - v <= 0x200:
            return 'var', v + d1, 'champ de %08X' % dessous
        k1 = bisect.bisect_left(vars_votees, v - 0x200)
        k2 = bisect.bisect_right(vars_votees, v + 0x200)
        ds = collections.Counter(vote(x)[0] - x for x in vars_votees[k1:k2] if vote(x))
        if ds:
            d, c = ds.most_common(1)[0]
            if c >= 3 and 4 * c >= 3 * sum(ds.values()):
                return 'var', v + d, 'champ (%d voisines %+d)' % (c, d)
        if 0x00200000 <= v < ZONE_MODULES_SALLE[0]:   # fichier de carte (PROGRAM.008-107, même taille dans les deux disques)
            return 'carte', v, 'supposée'
        if v >= 0x06000000:   # RAM haute hors des fichiers : 99 % des littéraux identiques
            return 'var', v, 'supposée (RAM haute)'
        return 'var', None, 'sans vote'

    utilisees = adresses_utilisees()
    lignes, bilan, sans = [], collections.Counter(), []
    for v in sorted(utilisees):
        zone, vj, meth = traduire(v)
        bilan[(zone if zone in ('var', 'salle', 'carte') else 'fichiers', meth.split(' ')[0])] += 1
        lignes.append('%-5s %08X %s %s' % (zone, v, '%08X' % vj if vj is not None else '--------', meth))
        if vj is None:
            sans.append((v, zone, meth, sorted(utilisees[v])))
    print('== Adresses utilisées par le portage : %d ==' % len(utilisees))
    for (z, m), c in sorted(bilan.items()):
        print('  %-8s %-16s %d' % (z, m, c))
    inchangees = sum(1 for l in lignes if l.split()[1] == l.split()[2])
    print('  inchangées : %d' % inchangees)
    print('== Alignement contredit par les littéraux (%d) ==' % len(conflits))
    for v, a, (vj, c) in conflits:
        print('  %08X : alignement %08X, littéraux %08X x%d' % (v, a, vj, c))
    print('== Sans équivalent (%d) ==' % len(sans))
    for v, zone, meth, src in sans:
        print('  %08X %-5s %-16s %s' % (v, zone, meth, ', '.join(src[:3]) + (' ...' if len(src) > 3 else '')))
    os.makedirs(os.path.dirname(sortie), exist_ok=True)
    texte = ('# Adresses du disque USA -> %s (outils/traduction/adresses_disque.py, docs/chantiers.md §5). Généré.\n' % famille
             + '# zone usa autre méthode ; zone : n° du fichier de code, var (hors fichiers), salle (modules des salles)\n'
             + '\n'.join(lignes) + '\n')
    if not os.path.isfile(sortie) or open(sortie, encoding='utf-8').read() != texte:   # date gardée si rien ne change
        with open(sortie, 'w', encoding='utf-8', newline='\n') as f:
            f.write(texte)
    print('table : %s' % sortie)


if __name__ == '__main__':
    main()
