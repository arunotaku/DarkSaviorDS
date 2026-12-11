# Vérificateur des salles (docs/chargeur_de_salle.md §9) : sh outils/verifier_salles/lancer.sh depuis la racine du
# projet (gcc du PC : msys2 de devkitPro, ou Linux). Compile salle_ram.c et salle.c de la DS avec stub/ (sans libnds).
set -e
RACINE="$(pwd)"; . outils/commun/chemins.sh   # EXTRAIT : dossier partagé (README.md)
V=outils/verifier_salles
O="${TMPDIR:-/tmp}/verifier_salles"
mkdir -p "$O"
# OPTI_RAM_MOTS=0 : RAM de verifier.c en ordre Saturn (systemes.h, F3b ; empreintes du pak = suite des octets Saturn, identiques).
# SALLE_LUES : octets de RAM lus par salle_ram_construire, empreinte des fichiers de salle (salle_fichier.h)
# Fichiers entiers du disque ($DISC, sinon $EXTRAIT/disc_us) : ceux de ds/nitrofiles/disque n'ont plus l'image des textures des cartes
# (construire.sh) ; salle.c (hors DS) y lit les pixels des textures (DISQUE_HORS_DS).
# Chemin écrit dans le programme : forme Windows sous msys2 (le gcc de msys2 fait un programme Windows, qui ne lit pas /f/...).
DISC="${DISC:-$EXTRAIT/disc_us}"   # disque choisi par construire.sh (exporté), sinon l'USA d'origine
DISC_C="$(cygpath -m "$DISC" 2>/dev/null || echo "$DISC")"
gcc -O2 -w -DOPTI_RAM_MOTS=0 -Wno-error=implicit-function-declaration -Wno-error=int-conversion -Wno-error=incompatible-pointer-types -DZONE_HORS_DS -DSALLE_LUES -DDECOR_LIGNES=16000 -I$V/stub -Ids/include \
    "-DDISQUE_HORS_DS=\"$DISC_C/PROGRAM.\"" \
    $V/verifier.c $V/stub/stub.c ds/source/salle_ram.c ds/source/salle.c ds/source/salle_fichier.c -lm -o "$O/verifier"
# salles, textures des cartes et plans des groupes pour la ROM : un seul fichier, ds/nitrofiles/salles.pak (salle_fichier.h).
# Anciens dossiers (fichier par salle, par carte) et reductions.bin de la ROM retirés : rangés dans salles.pak.
rm -rf ds/nitrofiles/salles ds/nitrofiles/textures
rm -f ds/nitrofiles/reductions.bin
mkdir -p "$EXTRAIT"
"$O/verifier" "$DISC" "$EXTRAIT/verifier_salles.txt" "$EXTRAIT/verifier_salles_details.txt" "$EXTRAIT/verifier_textures.txt" ds/nitrofiles/salles.pak "$EXTRAIT/reductions.bin"
