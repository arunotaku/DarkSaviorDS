#!/usr/bin/env python3
"""reglages/performances.xml -> ds/include/reglages_performances.h (appelé par ds/construire.sh).
Usage : reglages_performances.py entree.xml sortie.h"""
import re, sys

# frameskip : actif -> images affichées par seconde au moins (0 = pas de saut d'images ; 30 = jamais de saut, comme non)
VALEURS = {"non": 0, "oui": 15, "15": 15, "20": 20, "30": 0}

# Analyseur minimal sans expat (le Python de msys2 n'a pas pyexpat), comme reglages_cheats.py.
txt = re.sub(r"<!--.*?-->", "", open(sys.argv[1], encoding="utf-8").read(), flags=re.S)
fps = 0
for m in re.finditer(r"<option\b([^>]*?)/?>", txt):
    a = dict(re.findall(r'([\w-]+)\s*=\s*"([^"]*)"', m.group(1)))
    i, actif = a.get("id", "?"), a.get("actif")
    if i != "frameskip":
        sys.exit(f"reglages_performances : option '{i}' inconnue (frameskip)")
    if actif not in VALEURS:
        sys.exit(f"reglages_performances : actif doit être {' / '.join(VALEURS)} (option {i})")
    fps = VALEURS[actif]

sortie = ["// Généré par outils/extraction/reglages_performances.py depuis reglages/performances.xml. NE PAS ÉDITER.",
          "#ifndef REGLAGES_PERFORMANCES_H", "#define REGLAGES_PERFORMANCES_H", "",
          "// Saut d'images (main.c) : images affichées par seconde au moins ; 0 = pas de saut",
          f"#define FRAMESKIP_FPS_MIN {fps}", "#define FRAMESKIP (FRAMESKIP_FPS_MIN > 0)", "", "#endif", ""]
open(sys.argv[2], "w", encoding="utf-8", newline="\n").write("\n".join(sortie))
