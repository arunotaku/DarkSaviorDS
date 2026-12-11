"""Dossiers hors de git. Voir README.md, « Dossiers ».

Deux dispositions :
- dossier partagé (variable d'environnement DARK_SAVIOR, sinon parent du dépôt quand son jeu/ contient l'image) : jeu/, dumps/,
  decompilation/extrait, decompilation/outils/cheats.xml ;
- sinon, tout dans le dépôt : image dans jeu/, fichiers extraits dans extrait/ (créé à la construction).
Équivalents : outils/commun/chemins.bat (scripts .bat) et outils/commun/chemins.sh (scripts .sh, construire.sh).
"""
import os

RACINE = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))   # dépôt Dark Savior DS
IMAGE_US = 'Dark Savior (USA) (Track 1).bin'
if os.environ.get('DARK_SAVIOR') or os.path.isfile(os.path.join(os.path.dirname(RACINE), 'jeu', IMAGE_US)):
    PARTAGE = os.path.abspath(os.environ.get('DARK_SAVIOR') or os.path.dirname(RACINE))
    EXTRAIT = os.path.join(PARTAGE, 'decompilation', 'extrait')      # disques extraits et sorties des outils
else:
    PARTAGE = RACINE
    EXTRAIT = os.path.join(RACINE, 'extrait')
DECOMPILATION = os.path.join(PARTAGE, 'decompilation')

JEU = os.path.join(PARTAGE, 'jeu')                                   # BIN/CUE originaux US et JP
DISQUE_US = os.path.join(JEU, IMAGE_US)
DISQUE_JP = os.path.join(JEU, 'Dark Savior (Japan) (Track 1).bin')
CUE_US = os.path.join(JEU, 'Dark Savior (USA).cue')
DUMPS = os.path.join(PARTAGE, 'dumps')                               # captures Ymir (zips) et captures DS
SAVES = os.path.join(PARTAGE, 'saves')
ISO_AR = os.path.join(PARTAGE, 'iso_action_replay')
ISO_NOHSS = os.path.join(PARTAGE, 'iso_noHSS')
GHIDRA = os.path.join(DECOMPILATION, 'ghidra')                       # Ghidra, JDK, projet, travail, export
OUTILS_SATURN = os.path.join(DECOMPILATION, 'outils')                # ISO Saturn : construire_iso/nohss, cheats.xml, noHSS.xml
CHEATS = os.path.join(OUTILS_SATURN, 'cheats.xml')                   # triches : ROM DS (construire.sh) et ISO Saturn
