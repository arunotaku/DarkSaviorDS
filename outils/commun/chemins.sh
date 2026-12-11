# Dossiers hors de git (README.md, « Dossiers ») : . "$RACINE/outils/commun/chemins.sh", RACINE = dépôt. Équivalent de chemins.py.
# Deux dispositions :
#  - dossier partagé (variable DARK_SAVIOR, sinon parent du dépôt quand son jeu/ contient l'image) : jeu/, dumps/,
#    decompilation/extrait, decompilation/outils/cheats.xml ;
#  - sinon, tout dans le dépôt : image dans jeu/, fichiers extraits dans extrait/ (créé à la construction).
IMAGE_US="Dark Savior (USA) (Track 1).bin"
if [ -n "$DARK_SAVIOR" ]; then
	if command -v cygpath >/dev/null 2>&1; then PARTAGE="$(cygpath -u "$DARK_SAVIOR")"; else PARTAGE="$DARK_SAVIOR"; fi
	EXTRAIT="$PARTAGE/decompilation/extrait"
elif [ -f "$(dirname "$RACINE")/jeu/$IMAGE_US" ]; then
	PARTAGE="$(dirname "$RACINE")"
	EXTRAIT="$PARTAGE/decompilation/extrait"
else
	PARTAGE="$RACINE"
	EXTRAIT="$RACINE/extrait"
fi
JEU="$PARTAGE/jeu"
DISQUE_US="$JEU/$IMAGE_US"
DUMPS="$PARTAGE/dumps"
GHIDRA="$PARTAGE/decompilation/ghidra"
CHEATS="$PARTAGE/decompilation/outils/cheats.xml"   # triches de la ROM DS et de l'ISO Saturn (facultatif)
