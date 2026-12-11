"""Zones de code et routines du pilote son (pilote_son_routines.txt, relevées sur le PROGRAM.451 du disque USA) reportées sur le
PROGRAM.451 d'un autre disque (pilote du disque japonais : même pilote, code décalé de quelques octets par endroits).

Usage : python routines_disque.py PROGRAM.451(USA) PROGRAM.451(autre) pilote_son_routines.txt sortie.txt

Alignement des deux fichiers : ancres = suites de 8 octets uniques dans chacun, gardées dans l'ordre (plus longue sous-suite
croissante) ; une adresse prend le décalage de l'ancre qui la précède si celle qui la suit a le même (sinon : celle dont
l'instruction est identique). Lignes « code », « routine » et « constante » (m68k_traducteur.py : TOUR, FIN_TOUR, DEBUT_CODE,
TABLE) reportées ; une adresse sans équivalent arrête l'outil. docs/son.md
"""
import bisect
import collections
import sys

K = 8


def plus_longue_croissante(paires):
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


def ancres(a, b):
    def uniques(d):
        c = collections.Counter(d[i:i + K] for i in range(len(d) - K + 1))
        return {g for g, n in c.items() if n == 1}
    u = uniques(a) & uniques(b)
    pos_b = {b[i:i + K]: i for i in range(len(b) - K + 1) if b[i:i + K] in u}
    return plus_longue_croissante([(i, pos_b[a[i:i + K]]) for i in range(len(a) - K + 1) if a[i:i + K] in u])


def main():
    if len(sys.argv) != 5:
        sys.exit(__doc__)
    a, b = open(sys.argv[1], 'rb').read(), open(sys.argv[2], 'rb').read()
    lignes = open(sys.argv[3], encoding='utf-8').read().split('\n')
    if a == b:
        open(sys.argv[4], 'w', encoding='utf-8', newline='\n').write('\n'.join(lignes))
        return
    an = ancres(a, b)
    debuts = [i for i, _ in an]

    def report(v, fin=False):
        """Adresse v (début d'instruction, ou fin de zone si fin) dans l'autre fichier."""
        k = bisect.bisect_right(debuts, v - 1 if fin else v) - 1
        cands = []
        if k >= 0:
            cands.append(an[k][1] - an[k][0])
        if k + 1 < len(an):
            cands.append(an[k + 1][1] - an[k + 1][0])
        if len(cands) == 2 and cands[0] == cands[1]:
            return v + cands[0]
        # décalages différents de part et d'autre : celui dont les octets sont identiques (instruction ou fin de zone)
        bons = [d for d in dict.fromkeys(cands)
                if (a[v - 2:v] == b[v - 2 + d:v + d] if fin else a[v:v + 4] == b[v + d:v + d + 4])]
        if len(bons) == 1:
            return v + bons[0]
        sys.exit('routines_disque : %04X sans équivalent (décalages %s)' % (v, cands))

    out = ['# Généré par routines_disque.py depuis pilote_son_routines.txt (pilote du disque USA) : ne pas modifier.']
    for l in lignes:
        p = l.split()
        if not p or p[0].startswith('#'):
            out.append(l)
        elif p[0] == 'code':
            out.append('code %04X %04X' % (report(int(p[1], 16)), report(int(p[2], 16), fin=True)))
        elif p[0] == 'routine':   # FUN_<adresse> : nom refait (m68k_traducteur.py y lit le début de la routine)
            r = report(int(p[1], 16))
            nom = 'FUN_%08x' % r if p[2].lower() == 'fun_%08x' % int(p[1], 16) else p[2]
            out.append('routine %04X %s' % (r, nom))
        elif p[0] == 'constante':
            out.append('constante %s %04X%s' % (p[1], report(int(p[2], 16)), ''.join(' ' + x for x in p[3:])))
        else:
            out.append(l)
    open(sys.argv[4], 'w', encoding='utf-8', newline='\n').write('\n'.join(out))


if __name__ == '__main__':
    main()
