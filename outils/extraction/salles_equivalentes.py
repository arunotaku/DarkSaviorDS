#!/usr/bin/env python3
"""Salles équivalentes d'un Parallel à l'autre : salle du Parallel I et ses remplaçantes des tables de Parallel du jeu.
Sortie : docs/reference/salles_equivalentes.md (NE PAS ÉDITER). Noms et lieux : docs/reference/salles_parallels.md.

Sources [vérifié : PROGRAM.002 US] : 0x0601C73A choisit la table du Parallel : 0x40 (II) 0x0601C97A, 0x20 (III) 0x0601C9D6,
sinon (IV, V) 0x0601CA1E ; entrées de 4 octets (salle globale, remplaçante), fin 0xFFFF. Une remplaçante a le même rôle que sa
salle (même place dans le monde) : une correction d'une salle vaut pour toutes celles de sa ligne.
Usage : py -3 outils\\extraction\\salles_equivalentes.py [disc_us] [sortie.md]"""
import os
import re
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'commun'))
from chemins import EXTRAIT, RACINE   # noqa: E402

DISQUE = sys.argv[1] if len(sys.argv) > 1 else os.path.join(EXTRAIT, 'disc_us')
SORTIE = sys.argv[2] if len(sys.argv) > 2 else os.path.join(RACINE, 'docs', 'reference', 'salles_equivalentes.md')
TABLE = os.path.join(RACINE, 'docs', 'reference', 'salles_parallels.md')
p2 = open(os.path.join(DISQUE, 'PROGRAM.002'), 'rb').read()
B2 = 0x0600C000
W2 = lambda a: int.from_bytes(p2[a - B2:a - B2 + 2], 'big')


def table4(t):
    r, e = {}, t
    while W2(e) != 0xFFFF:
        r[W2(e)] = W2(e + 2)
        e += 4
    return r


TABLES = [('II', table4(0x0601C97A)), ('III', table4(0x0601C9D6)), ('IV / V', table4(0x0601CA1E))]

# salles_parallels.md : | Salle_pX | Glob. | Source | Jamais | Lieu |
nom, lieu = {}, {}
for l in open(TABLE, encoding='utf-8'):
    m = re.match(r'\| ([^|]+?) \| ([0-9A-F]{3}) \| [^|]*\| [^|]*\| ([^|]*?) \|', l)
    if m:
        g = int(m[2], 16)
        nom[g], lieu[g] = m[1], m[3]


def dit(g):
    n = nom.get(g, '%03X' % g)
    li = lieu.get(g, '—')
    return n if li in ('—', '') else '%s (%s)' % (n, li)


pere = {}


def racine(g):
    while pere.setdefault(g, g) != g:
        g = pere[g]
    return g


for _, t in TABLES:
    for a, b in t.items():
        pere[racine(a)] = racine(b)
groupes = {}
for g in list(pere):
    groupes.setdefault(racine(g), set()).add(g)
lignes = sorted((sorted(m, key=lambda g: nom.get(g, '')) for m in groupes.values()), key=lambda m: nom.get(m[0], ''))
with open(SORTIE, 'w', encoding='utf-8', newline='\n') as f:
    f.write('# Salles équivalentes entre Parallels\n\n')
    f.write('Généré par `outils/extraction/salles_equivalentes.py` (tables de Parallel de PROGRAM.002 US). NE PAS ÉDITER.\n\n')
    f.write('Une ligne = une même salle du monde dans chaque Parallel : salle d\'origine et remplaçantes des tables de Parallel '
            '(0x0601C73A : II 0x0601C97A, III 0x0601C9D6, IV et V 0x0601CA1E), chaînes comprises. Une correction d\'une salle '
            'vaut pour toute sa ligne. Salle absente : aucune remplaçante, la même salle sert à tous ses Parallels '
            '(`salles_parallels.md`, noms et lieux).\n\n')
    f.write('| Salles (toutes les occurrences) | Lieu |\n|---|---|\n')
    for m in lignes:
        li = sorted({lieu.get(g, '—') for g in m} - {'—', ''})
        f.write('| %s | %s |\n' % (' = '.join(nom.get(g, '%03X' % g) for g in m), ' / '.join(li) or '—'))
    f.write('\nGroupes : %d ; remplaçantes : %d (II %d, III %d, IV / V %d).\n' % (len(lignes), sum(len(t) for _, t in TABLES),
                                                                                   *(len(t) for _, t in TABLES)))
print(SORTIE)
