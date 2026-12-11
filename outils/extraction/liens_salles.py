#!/usr/bin/env python3
"""Liens sans fondu (modes 4 et 3) entre salles d'une même carte -> ds/include/liens_salles.h (appelé par ds/construire.sh).
Table unique des groupes de salles (docs/chargeur_de_salle.md §9) : salle.c prépare d'avance les salles reliées à la salle
d'entrée en suivant ces liens.

Deux sources [vérifié : désassemblage PROGRAM.002 / 003] :
- portes : tables 0x06021CA8 et 0x0602298E de PROGRAM.002 (0x0601BB56), 6 octets, paires 2k <-> 2k+1 ; entrée +5 bit 0x80 =
  mode 4 : lien de la salle de l'entrée vers celle de l'autre entrée de la paire (comme 0x0601BB56) ;
- scripts : natives de PROGRAM.003 (tables 0x27A048, 0x27E410, 0x281B28, 0x282594) de la forme
  « mov.l r1 = enregistrement ; mov.l r0 = 0x0027EB5A ou 0x00282CA0 ; jmp @r0 » (ou qui tombent dans 0x00282CA0) : copie de
  l'enregistrement de 32 mots (1er mot = salle globale) vers l'arrivée 0x060FDD7A et 0x060FDD44 = 4. Salle de départ = salle d'un
  acteur de carte dont le script appelle la native (opcodes 5A / 5B n ; scripts 0x285D7C, n° d'acteur comme
  outils/diagnostic/ou_native.py). Lien du départ vers l'arrivée.
  Aussi les natives mode 3 (chargement sans fondu ni noir sur Saturn, ex. 0x0027EAD6 : 055_00_p2 -> 055_01_p2) de la forme
  « mov.l r1 = enregistrement ; bsr copie ; mov.l r0 = 0x060FDD44 ; mov #3, r1 ; mov.w r1, @r0 » : sans salle préparée, la DS
  poserait un noir (main.c, vdp2_rendu_noir_chargement) que la Saturn ne montre pas.
Liens gardés : même carte (la Saturn ne relit rien, 0x0600DB84). Salle globale -> carte : table 0x06020348 (0x32C entrées).
Usage : liens_salles.py dossier_du_disque sortie.h"""
import collections
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'commun'))
from carte_data import Carte
from adresses import A   # adresses du disque choisi (DS_FAMILLE)

DISQUE = sys.argv[1]
p2 = open(os.path.join(DISQUE, 'PROGRAM.002'), 'rb').read()
p3 = open(os.path.join(DISQUE, 'PROGRAM.003'), 'rb').read()
B2, B3 = 0x0600C000, 0x0027A000   # adresses de chargement
L3 = lambda a: int.from_bytes(p3[a - B3:a - B3 + 4], 'big')
W3 = lambda a: int.from_bytes(p3[a - B3:a - B3 + 2], 'big')
W2 = lambda a: int.from_bytes(p2[a - B2:a - B2 + 2], 'big')
O2 = lambda a: p2[a - B2]

SALLES, NB_GLOBALES = A(0x06020348), 0x32C
carte_de = lambda g: (O2(SALLES + 8 * g), O2(SALLES + 8 * g + 1))   # (fichier - 8, salle dans la carte)
globales = collections.defaultdict(list)
for g in range(NB_GLOBALES):
    globales[carte_de(g)].append(g)

liens = set()   # (de, vers, source)

# portes
for t in (A(0x06021CA8), A(0x0602298E)):
    e = t
    while W2(e) != 0xFFFF:
        if O2(e + 5) & 0x80:
            autre = t + 6 * (((e - t) // 6) ^ 1)
            liens.add((W2(e), W2(autre), 'porte'))
        e += 6

# natives mode 4
natives = {}
for base, tab, nb in ((0, A(0x0027A048), 500), (500, A(0x0027E410), 400), (900, A(0x00281B28), 100), (1000, A(0x00282594), 200)):
    for i in range(nb):
        natives[base + i] = L3(tab + 4 * i)
MODE4 = (A(0x0027EB5A), A(0x00282CA0))
arrivee = {}
for n, a in natives.items():
    if not B3 <= a < B3 + len(p3) - 32:
        continue
    r = {}
    for x in range(a, a + 24, 2):
        if x == MODE4[1]:
            if 1 in r:
                arrivee[n] = r[1]
            break
        op = W3(x)
        if op >> 12 == 0xD:                                      # mov.l @(disp, pc), rn
            r[(op >> 8) & 15] = L3(((x + 4) & ~3) + 4 * (op & 0xFF))
        elif op == 0x402B:                                       # jmp @r0
            if r.get(0) in MODE4 and 1 in r:
                arrivee[n] = r[1]
            break
        elif op == 0x000B or op & 0xF0FF in (0x400B, 0x402B):   # rts, jsr, jmp par un autre registre
            break

# natives mode 3 [vérifié : désassemblage 0x0027B02A, 0x0027EAD6, 0x00281D72]
MODE = A(0x060FDD44)
for n, a in natives.items():
    if not B3 <= a < B3 + len(p3) - 32:
        continue
    r, enr = {}, None
    for x in range(a, a + 24, 2):
        op = W3(x)
        if op >> 12 == 0xD:                                      # mov.l @(disp, pc), rn
            r[(op >> 8) & 15] = L3(((x + 4) & ~3) + 4 * (op & 0xFF))
            if (op >> 8) & 15 == 1 and enr is None:
                enr = r[1]
        elif op >> 12 == 0xE:                                    # mov #imm, rn
            r[(op >> 8) & 15] = ('imm', op & 0xFF)
        elif op == 0x2011:                                       # mov.w r1, @r0
            if r.get(0) == MODE and r.get(1) == ('imm', 3) and enr is not None and B3 <= enr < B3 + len(p3):
                arrivee[n] = enr
            break
        elif op == 0x000B or op & 0xF0FF in (0x400B, 0x402B):   # rts, jsr, jmp
            break

SCR0, SCR1 = A(0x00287090), 0x290000   # scripts des acteurs (jusqu'à la fin de PROGRAM.003)
SCR = p3[SCR0 - B3:SCR1 - B3]
debuts = sorted((L3(A(0x00285D7C) + 4 * i), i) for i in range(1220))
script_de = lambda x: max(((s, i) for s, i in debuts if s <= x), default=(0, None))[1]
salles_du_script = collections.defaultdict(set)
for c in range(100):
    chemin = os.path.join(DISQUE, 'PROGRAM.%03d' % (c + 8))
    if not os.path.exists(chemin):
        continue
    C = Carte(chemin)
    for s in range(C.nb_salles):
        for (_t, _x, _y, _z, d, m5) in C.acteurs_bruts(s):
            if not m5 & 0x20:
                salles_du_script[(d & 0x3FF) | ((m5 & 1) << 10)].add((c, s))
for n, enr in arrivee.items():
    vers = W3(enr)
    if vers >= NB_GLOBALES:
        continue
    for op in (0x5A, 0x5B):
        motif = bytes([op, n >> 8, n & 0xFF])
        i = SCR.find(motif)
        while i != -1:
            for cs in salles_du_script[script_de(SCR0 + i)]:
                for de in globales[cs]:
                    liens.add((de, vers, 'native %d' % n))
            i = SCR.find(motif, i + 1)

nom = lambda g: '%03d_%02d' % (carte_de(g)[0] + 8, carte_de(g)[1])
garde = {}
for de, vers, src in sorted(liens):
    if de != vers and de < NB_GLOBALES and vers < NB_GLOBALES and carte_de(de)[0] == carte_de(vers)[0]:
        garde.setdefault((de, vers), src)
sortie = ['// Généré par outils/extraction/liens_salles.py depuis le disque. NE PAS ÉDITER.',
          '// Liens sans fondu (modes 4 et 3) d\'une salle globale vers une autre de la même carte : portes et scripts.',
          '#ifndef LIENS_SALLES_H', '#define LIENS_SALLES_H', '',
          '#define LIENS_SALLES_NB %d' % len(garde),
          'static const unsigned short liens_salles[LIENS_SALLES_NB][2] = {']
for (de, vers), src in sorted(garde.items(), key=lambda kv: (carte_de(kv[0][0]), kv[0])):
    sortie.append('\t{0x%03X, 0x%03X},   // %s -> %s (%s)' % (de, vers, nom(de), nom(vers), src))
sortie += ['};', '', '#endif', '']
open(sys.argv[2], 'w', encoding='utf-8', newline='\n').write('\n'.join(sortie))
