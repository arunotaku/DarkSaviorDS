#!/bin/bash
# Construit la ROM DS (macOS, Linux ou msys2 sous Windows). Usage : ./construire.sh [viewer | public | sansdebug] [image]
# Chaque étape est refaite seulement si ses entrées ont changé (clé dans ds/.empreintes/ ou ds/.empreinte_*) ; les étapes
# indépendantes tournent en parallèle ; le résumé donne « inchangé » ou la durée de chaque étape. docs/decompilation.md §2.
# Salles : faites ici par le vérificateur des salles (nitrofiles/salles.pak, code de ds/source/salle_ram.c compilé pour le PC) ;
# la DS les charge si le jeu n'a pas changé leurs données (docs/chargement_salles.md).
# make ne supporte pas les espaces dans les chemins (« Dark Savior DS ») : on compile une copie dans un
# dossier temporaire puis on rapatrie le .nds.
set -e
# « construire.sh viewer » (construire_viewer.bat, extra local non publié) : ROM viewer ds/DarkSaviorDS_Viewer.nds (source/viewer.c, VIEWER = 1), objets partagés avec le jeu ; sans sprites, effets, titre ni son.
# « construire.sh public » (construire.bat public) : ce que donne l'arbre publié (outils/publication/publier.py), sans les extras
# locaux (code du jeu réécrit à la main, jamais publié : EXTRAS ; le générateur traduit alors ces routines), sans triches ni carte
# mémoire. À faire avant chaque publication ; la logique est régénérée à chaque changement de mode.
# « construire.sh sansdebug » (Dark Savior.pyw, bouton DS) : même ROM que « public » (ce qu'aura le public : sans extras, triches,
# diagnostic ni écran du bas), avec n'importe quel disque. Construction locale (sans mode ; bouton DS debug) : extras (USA),
# triches de cheats.xml (tout disque), diagnostic (perf.txt, captures) et écran du bas (reglages/debug.xml).
# Disque (docs/organisation.md « Disque ») : une image (.cue, piste 1 en .bin, ou .iso) donnée en argument, ou glissée sur
# construire.bat, devient le disque de la construction et reste retenue dans ds/.disque ; sinon l'image USA de jeu/. Toute image
# du programme USA convient (USA d'origine, ISO traduite de DSTrad...) : outils/commun/disque.py.
MODE=""; CHOIX=""
for a in "$@"; do
	case "$a" in
		*.cue|*.CUE|*.bin|*.BIN|*.iso|*.ISO) CHOIX="$(cygpath -u "$a" 2>/dev/null || echo "$a")" ;;
		*) MODE="$a" ;;
	esac
done
EXTRAS=(source/saturn_main.c source/feux_445.c include/module_445.h include/module_445_noyaux.h include/module_497.h)
ICI="$(cd "$(dirname "$0")" && pwd)"
RACINE="$(dirname "$ICI")"
. "$RACINE/outils/commun/chemins.sh"   # dossiers : JEU, DISQUE_US, EXTRAIT, CHEATS (README.md)
export DS_PUBLIC=0   # lu par generer_saturn_c.py
if [ "$MODE" = public ] || [ "$MODE" = sansdebug ]; then DS_PUBLIC=1; CHEATS=""; fi
# Diagnostic (perf.txt et captures L+R+Select, systemes.h) : local seulement, quand ses outils sont là ; la ROM publique n'écrit
# rien sur la carte SD hors des sauvegardes. Lu par le Makefile et modules.sh.
export DIAG=""
if [ "$DS_PUBLIC" = 0 ] && [ -d "$RACINE/outils/diagnostic" ]; then DIAG="-DPERF_JOURNAL=1 -DCAPTURE_RAM=1"; fi
DEBUT=$(date +%s%N)

# msys2 sous Windows : /opt/devkitpro est monté par msys2/etc/fstab (chemin Windows fixe). Si devkitPro a changé de lecteur
# (D: -> F:) et que le montage est resté sur l'ancien, on prend le devkitPro qui contient ce msys2.
if [ -n "$DEVKITARM" ] && [ ! -f "$DEVKITARM/ds_rules" ] && command -v cygpath >/dev/null; then
	DEVKITPRO="$(dirname "$(cygpath -u "$(cygpath -m /)")")"
	export DEVKITPRO DEVKITARM="$DEVKITPRO/devkitARM"
	echo "devkitPro pris dans $DEVKITPRO (montage /opt/devkitpro introuvable : corriger msys2/etc/fstab)"
fi
export DEVKITPRO="${DEVKITPRO:-/opt/devkitpro}"
export DEVKITARM="$DEVKITPRO/devkitARM"
export PATH="$DEVKITPRO/tools/bin:$DEVKITARM/bin:$PATH"
TMP="${TMPDIR:-/tmp}/darksavior_ds_build"
JOURNAL="${TMPDIR:-/tmp}/darksavior_ds_journal"
EMP="$ICI/.empreintes"
NPROC="$(nproc 2>/dev/null || echo 2)"
CIBLE=DarkSaviorDS
[ "$MODE" = viewer ] && CIBLE=DarkSaviorDS_Viewer
[ "$MODE" != viewer ] || [ -f "$ICI/source/viewer.c" ] || { echo "Viewer absent (extra local : source/viewer.c)"; exit 1; }
rm -rf "$JOURNAL"; mkdir -p "$JOURNAL" "$EMP"

# ---------------------------------------------------------------------------------------------------------------------
# Outils des étapes
# ---------------------------------------------------------------------------------------------------------------------
ms() { echo $(( $(date +%s%N) / 1000000 )); }
duree() { local t=$1; if [ "$t" -lt 1000 ]; then echo "${t} ms"; else echo "$(( t / 1000 )),$(( t % 1000 / 100 )) s"; fi; }
cle() { cat "$@" | md5sum | cut -d' ' -f1; }                                   # contenu de petits fichiers
cle_stat() { find "$@" -type f -printf '%p %s %T@\n' | sort | md5sum | cut -d' ' -f1; }   # nom, taille, date des gros fichiers (sans les lire)
# a_jour FICHIER_CLE CLE SORTIE... : vrai si la clé est celle de la dernière réussite et que toutes les sorties existent
a_jour() { local f="$1" c="$2" s; shift 2; for s in "$@"; do [ -e "$s" ] || return 1; done; [ "$(cat "$f" 2>/dev/null)" = "$c" ]; }
etat() { echo "$1" > "$JOURNAL/$ETAPE.etat"; }                                  # « inchangé » ou « refait »
# generer_h SCRIPT ENTREE SORTIE : écrit la sortie seulement si son contenu change (la date reste : pas de recompilation)
generer_h() { python3 "$1" "$2" "$3.tmp" && { if cmp -s "$3.tmp" "$3"; then rm -f "$3.tmp"; else mv -f "$3.tmp" "$3"; fi; }; }
# synchro SOURCE DESTINATION : copie ce qui diffère (taille ou date, plus ancien compris), retire ce qui n'est plus dans la source.
# Pas « cp -u » (plus récent seulement) : le dossier temporaire est partagé avec l'essai public (F:\EssaiDS), dont les fichiers
# du disque USA, extraits plus tard, étaient plus récents que ceux d'un autre disque et restaient dans la ROM.
synchro() {
	mkdir -p "$2"
	(cd "$1" && find . -type f -printf '%p\t%s\t%T@\n' | sed 's/\.[0-9]*$//' | LC_ALL=C sort) > "$JOURNAL/syn1"
	(cd "$2" && find . -type f -printf '%p\t%s\t%T@\n' | sed 's/\.[0-9]*$//' | LC_ALL=C sort) > "$JOURNAL/syn2"
	LC_ALL=C comm -23 "$JOURNAL/syn1" "$JOURNAL/syn2" | cut -f1 | while IFS= read -r f; do
		mkdir -p "$2/${f%/*}"; cp -p "$1/$f" "$2/$f"
	done
	cut -f1 "$JOURNAL/syn1" | LC_ALL=C sort > "$JOURNAL/syn1n"; cut -f1 "$JOURNAL/syn2" | LC_ALL=C sort > "$JOURNAL/syn2n"
	LC_ALL=C comm -13 "$JOURNAL/syn1n" "$JOURNAL/syn2n" | while IFS= read -r f; do rm -f "$2/$f"; done
	# dossiers vides absents de la source (ndstool les met dans la ROM : table des fichiers et en-tête changent)
	(cd "$2" && find . -mindepth 1 -depth -type d -empty) | while IFS= read -r f; do [ -d "$1/$f" ] || rmdir "$2/$f"; done
}
# lancer ETAPE LIBELLE FONCTION : étape en parallèle, journal dans $JOURNAL/ETAPE.log ; attendre : résumé dans l'ordre de lancement
PIDS=(); NOMS=(); LIBS_E=()
lancer() {
	local nom="$1" lib="$2" fn="$3"
	( set +e; t=$(ms); ETAPE="$nom"; ( set -e; "$fn" ) > "$JOURNAL/$nom.log" 2>&1; rc=$?; echo "$rc $(( $(ms) - t ))" > "$JOURNAL/$nom.fin" ) &
	PIDS+=($!); NOMS+=("$nom"); LIBS_E+=("$lib")
}
attendre() {
	local i nom rc t e echec=0
	for i in "${!PIDS[@]}"; do
		wait "${PIDS[$i]}" || true; nom="${NOMS[$i]}"
		read -r rc t < "$JOURNAL/$nom.fin"
		e="$(cat "$JOURNAL/$nom.etat" 2>/dev/null || echo refait)"
		if [ "$rc" != 0 ]; then
			printf '  %-46s ÉCHEC\n' "${LIBS_E[$i]}"; sed 's/^/      /' "$JOURNAL/$nom.log"; echo "$nom: échec" >> "$JOURNAL/echecs"; echec=1
		elif [ "$e" = inchangé ]; then printf '  %-46s inchangé\n' "${LIBS_E[$i]}"
		else printf '  %-46s %s\n' "${LIBS_E[$i]}" "$(duree "$t")"; fi
	done
	PIDS=(); NOMS=(); LIBS_E=()
	[ "$echec" = 0 ] || { echo "Construction arrêtée : une étape a échoué (journal ci-dessus)."; exit 1; }
}

# ---------------------------------------------------------------------------------------------------------------------
# Étapes de préparation (indépendantes entre elles, sauf mention)
# ---------------------------------------------------------------------------------------------------------------------
# Disque choisi (en tête) -> DISQUE (piste 1) et DISC (ses fichiers PROGRAM.*, un dossier par disque : extrait/disc_us pour
# l'USA d'origine, que les outils de diagnostic lisent aussi). Reconnu de nouveau seulement si l'image a changé (taille, date).
# Une image donnée n'est retenue (ds/.disque) qu'une fois reconnue : une image refusée ne bloque pas la construction suivante.
DISQUE="$DISQUE_US"
if [ -n "$CHOIX" ]; then
	DISQUE="$CHOIX"
	[ -f "$DISQUE" ] || { echo "Image du disque introuvable : $DISQUE"; exit 1; }
elif [ -f "$ICI/.disque" ]; then
	DISQUE="$(cat "$ICI/.disque")"
	[ -f "$DISQUE" ] || { echo "Disque retenu introuvable : $DISQUE (glisser une autre image sur construire.bat, ou supprimer ds/.disque pour reprendre l'image USA de jeu/)"; exit 1; }
fi
[ -f "$DISQUE" ] || { echo "Image du disque introuvable : $DISQUE (README.md)"; exit 1; }
c0="$DISQUE $(cle_stat "$DISQUE")"
# .cue : la piste 1 qu'il nomme est vue par la date des .bin de son dossier
case "$DISQUE" in *.cue|*.CUE) c0="$c0 $(cle_stat "$(dirname "$DISQUE")" -maxdepth 1 -iname '*.bin')" ;; esac
if [ "$(head -1 "$EMP/disque_choisi" 2>/dev/null)" != "$c0" ]; then
	python3 "$RACINE/outils/commun/disque.py" "$DISQUE" "$EXTRAIT" > "$JOURNAL/disque" || exit 1
	{ echo "$c0"; tr -d '\r' < "$JOURNAL/disque"; } > "$EMP/disque_choisi"
fi
[ -n "$CHOIX" ] && echo "$CHOIX" > "$ICI/.disque"
{ read -r _; read -r DISQUE; read -r DISC; read -r LIBELLE_DISQUE; read -r FAMILLE || FAMILLE=us; } < "$EMP/disque_choisi"
# Famille du programme (disque.py) : us, jp (Japon), eu (Europe). Hors USA, les adresses du portage (écrites pour le disque USA)
# passent par reglages/adresses_<famille>.txt (outils/commun/adresses.py : générateur, A(...) du code DS, codes Action Replay des
# triches) ; les extras locaux (code USA réécrit à la main) sont laissés de côté. docs/chantiers.md §5
FAMILLE="${FAMILLE:-us}"
export DS_FAMILLE="$FAMILLE"
echo "== Disque : $LIBELLE_DISQUE =="
# Fichiers du disque : PROGRAM.* de l'image, extraits dans $DISC ; extraits de nouveau quand l'image change (extraire.py ne
# réécrit que les fichiers différents : seules les étapes qui les lisent sont refaites).
if [ ! -f "$DISC/.extrait" ] || [ "$(cat "$DISC/.image" 2>/dev/null)" != "$c0" ]; then
	echo "== Extraction des fichiers du disque =="
	python3 "$RACINE/outils/extraction/extraire.py" "$DISQUE" "$DISC"
	echo "$c0" > "$DISC/.image"
fi
export DISC   # lu par outils/verifier_salles/lancer.sh
# Table d'adresses du disque (hors USA) refaite quand l'image USA est là : alignement des deux programmes (2 s), sur les adresses
# écrites dans le code (ajoutées depuis la dernière table comprises). Sans l'image USA : table livrée (reglages/).
if [ "$FAMILLE" != us ] && [ -f "$DISQUE_US" ]; then
	if [ ! -f "$EXTRAIT/disc_us/.extrait" ]; then
		echo "== Extraction des fichiers du disque USA (table d'adresses) =="
		python3 "$RACINE/outils/extraction/extraire.py" "$DISQUE_US" "$EXTRAIT/disc_us"
	fi
	python3 "$RACINE/outils/traduction/adresses_disque.py" "$FAMILLE" "$DISC" "" "$EXTRAIT/disc_us" > "$JOURNAL/adresses" 		|| { cat "$JOURNAL/adresses"; exit 1; }
	sed -n '/^== Sans équivalent/,/^table/p' "$JOURNAL/adresses" | grep -v '^table' | sed 's/^/  /'
fi
[ "$FAMILLE" = us ] || [ -f "$RACINE/reglages/adresses_$FAMILLE.txt" ] || { echo "Table d'adresses absente : reglages/adresses_$FAMILLE.txt"; exit 1; }
python3 "$RACINE/outils/commun/adresses.py"   # ds/include/adresses_disque.h : A(...) pour cette famille
# Code DS : une adresse dont la place change, écrite sans A(...), viserait le programme USA (outils/traduction/adresses_code_ds.py)
if [ "$FAMILLE" != us ]; then
	python3 "$RACINE/outils/traduction/adresses_code_ds.py" --verifier > "$JOURNAL/adresses_code" \
		|| { cat "$JOURNAL/adresses_code"; echo "Lancer : python outils/traduction/adresses_code_ds.py (écrit les A(...))"; exit 1; }
fi
# USA d'origine : reglages_reductions.py y refait reglages/reductions_empreintes.txt, qui retrouve les textures sur un autre disque
export DS_DISQUE_USA_ORIGINE=0
case "$DISC" in */disc_us|*\\disc_us) DS_DISQUE_USA_ORIGINE=1 ;; esac
CLE_DISC="$(cle_stat "$DISC" -maxdepth 1 -name 'PROGRAM.*')"
CLE_OUTILS="$(cle "$RACINE"/outils/extraction/*.py "$RACINE"/outils/commun/*.py)"

# logique traduite + état de départ (hi.bin, lo.bin) par l'initialisation du jeu exécutée sur le disque choisi.
# Régénérée seulement si le traducteur, ses listes ou les fichiers du disque ont changé (empreinte des sources) : sinon saturn_logique.c garde sa date et
# make ne le recompile pas. Forcer : supprimer ds/.empreinte_logique. Viewer : seulement si absente ou faite sur un autre disque
# (il ne lit que hi.bin / lo.bin, mais aux adresses du disque choisi : ds/.disque_logique).
s_logique() {
	local emp e d; emp="$( { cat "$RACINE"/outils/traduction/*.py "$RACINE/outils/traduction/cibles_dynamiques.txt" "$RACINE"/outils/commun/*.py
		cat "$RACINE"/reglages/adresses_*.txt 2>/dev/null
		echo "public=$DS_PUBLIC disque=$CLE_DISC famille=$FAMILLE"; for e in "${EXTRAS[@]}"; do [ -f "$ICI/$e" ] && echo "$e"; done; } | md5sum | cut -d' ' -f1)"
	d="$(echo "disque=$CLE_DISC famille=$FAMILLE" | md5sum | cut -d' ' -f1)"
	if [ ! -f "$ICI/source/saturn_logique_0.c" ] || [ ! -f "$ICI/nitrofiles/saturn/hi.bin" ] \
	   || [ "$d" != "$(cat "$ICI/.disque_logique" 2>/dev/null)" ] \
	   || { [ "$MODE" != viewer ] && [ "$emp" != "$(cat "$ICI/.empreinte_logique" 2>/dev/null)" ]; }; then
		python3 "$RACINE/outils/traduction/generer_saturn_c.py" "$DISQUE"
		echo "$emp" > "$ICI/.empreinte_logique"; echo "$d" > "$ICI/.disque_logique"
	else etat inchangé; fi
}

# salles : fichiers du disque lus par le jeu (lecteur CD remplacé par saturn_service : PROGRAM.* de moins de 1 Mo, 55 Mo), réductions
# de textures, puis vérificateur des salles (docs/chargeur_de_salle.md §9) qui construit chaque salle avec salle_ram.c et salle.c
# compilés pour le PC (gcc de msys2) : nitrofiles/salles.pak, extrait/verifier_*.txt.
s_salles() {
	local c0 c1 ok=1
	# Copie dans la ROM, sans ce que la DS ne lit jamais (docs/chargement_salles.md « ROM ») :
	#  - cartes PROGRAM.008-107 sans l'image des textures (octets 0x800-0x40000 : la DS prend les pixels dans salles.pak ; saturn_rt.c
	#    rend des zéros à leur place) : octets 0-0x7FF puis 0x40000-fin ; -24,8 Mo ;
	#  - banques brutes 484, 486-490 et partie commune 494 (son.c lit
	#    son/banque_*.bin et son/commune.bin), 496 (GAME OVER : service, saturn_rt.c 0x0601E258) ; -1,4 Mo. Gardés : 451 (pilote son),
	#    453-454 et suivants (séquences : table 0x291280 de PROGRAM.006 en n° GFS = PROGRAM + 2), 439-454 (fonds, GFS 0x1B9 + k).
	# Le vérificateur des salles lit les fichiers entiers de $DISC.
	# Copie datée du moment (cp sans -p) : les fichiers extraits des disques USA et Japon ont la même date, et 61 d'entre eux la
	# même taille ; synchro (taille, date) gardait alors dans le dossier temporaire ceux du disque précédent (PROGRAM.001-005,
	# 325, 451 : pilote son).
	c0="$CLE_DISC-rom4"
	if ! a_jour "$EMP/disque" "$c0" "$ICI/nitrofiles/disque"; then
		rm -rf "$ICI/nitrofiles/disque"; mkdir -p "$ICI/nitrofiles/disque"
		local f n
		for f in "$DISC"/PROGRAM.*; do
			n=$((10#${f##*.}))
			[ "$(stat -c %s "$f")" -lt 1048576 ] || continue
			case " 484 486 487 488 489 490 494 496 " in *" $n "*) continue ;; esac
			if [ "$n" -ge 8 ] && [ "$n" -le 107 ]; then
				{ head -c 2048 "$f"; tail -c +262145 "$f"; } > "$ICI/nitrofiles/disque/${f##*/}"
			else
				cp "$f" "$ICI/nitrofiles/disque/"
			fi
		done
		echo "$c0" > "$EMP/disque"; ok=0
	fi
	# textures réduites de moitié (reglages/reductions.xml) -> extrait/reductions.bin (pixels déjà réduits, rangés ensuite dans
	# salles.pak par le vérificateur) + include/reglages_reductions.h + include/textures_us.h (n° USA, viewer)
	c1="$(cle "$RACINE/reglages/reductions.xml")-$(cat "$RACINE/reglages/reductions_empreintes.txt" 2>/dev/null | md5sum)-$CLE_DISC-$CLE_OUTILS"
	if ! a_jour "$EMP/reductions" "$c1" "$EXTRAIT/reductions.bin" "$ICI/include/reglages_reductions.h" "$ICI/include/textures_us.h"; then
		mkdir -p "$EXTRAIT"
		python3 "$RACINE/outils/extraction/reglages_reductions.py" "$RACINE/reglages/reductions.xml" "$DISC" "$EXTRAIT/reductions.bin" "$ICI/include/reglages_reductions.h"
		echo "$c1" > "$EMP/reductions"; ok=0
	fi
	# liens sans fondu entre salles (portes et scripts mode 4) -> include/liens_salles.h, table des groupes de salle.c
	c1="$CLE_DISC-$CLE_OUTILS"
	if ! a_jour "$EMP/liens_salles" "$c1" "$ICI/include/liens_salles.h"; then
		generer_h "$RACINE/outils/extraction/liens_salles.py" "$DISC" "$ICI/include/liens_salles.h"
		echo "$c1" > "$EMP/liens_salles"; ok=0
	fi
	# Refait seulement si les réductions, ce code ou les fichiers du disque ont changé (forcer : supprimer ds/.empreinte_reductions).
	local er; er="$( { cat "$RACINE/reglages/reductions.xml" "$ICI/include/liens_salles.h" "$ICI/source/salle.c" "$ICI/source/salle_ram.c" "$ICI/include/salle.h" "$ICI/source/salle_fichier.c" "$ICI/include/salle_fichier.h" "$RACINE"/outils/verifier_salles/*.c "$RACINE"/outils/verifier_salles/*.sh "$RACINE"/outils/verifier_salles/stub/*; echo "$CLE_DISC"; } | md5sum | cut -d' ' -f1)"
	if [ "$er" != "$(cat "$ICI/.empreinte_reductions" 2>/dev/null)" ] || [ ! -f "$EXTRAIT/verifier_salles.txt" ] || [ ! -f "$ICI/nitrofiles/salles.pak" ] || [ ! -f "$EXTRAIT/reductions.bin" ]; then
		(cd "$RACINE" && sh outils/verifier_salles/lancer.sh > /dev/null) || { echo "vérificateur des salles en échec (erreur gcc ou décor commun ci-dessus)"; return 1; }
		echo "$er" > "$ICI/.empreinte_reductions"; ok=0
	fi
	# Journal (docs/chargement_salles.md §4) : ERREUR à chaque construction ; groupes seulement quand ils changent (mieux / pire),
	# comparés à ds/.empreintes/salles_groupes. Source : extrait/salles_etat.txt (verifier.c) ; détail : extrait/verifier_salles.txt.
	local et="$EXTRAIT/salles_etat.txt" ref="$EMP/salles_groupes"
	grep '^ERREUR ' "$et" > "$JOURNAL/avertissements" 2>/dev/null || true
	grep '^GROUPE ' "$et" > "$JOURNAL/groupes" 2>/dev/null || true
	if [ -f "$et" ] && ! cmp -s "$ref" "$JOURNAL/groupes"; then
		touch "$ref"
		awk 'FILENAME == ARGV[1] { a[$2] = $3 "/" $4; next }
		     { n[$2] = $3 "/" $4; m[$2] = $5 }
		     END {
		       for (s in n) if (!(s in a)) print "PIRE   " s " : " n[s] " salles prêtes (manque " m[s] "), avant : toutes"
		       else if (a[s] != n[s]) print (n[s] + 0 > a[s] + 0 ? "MIEUX  " : "PIRE   ") s " : " n[s] " salles prêtes (manque " m[s] "), avant : " a[s]
		       for (s in a) if (!(s in n)) print "MIEUX  " s " : toutes les salles prêtes, avant : " a[s]
		     }' "$ref" "$JOURNAL/groupes" | sort -k2 >> "$JOURNAL/avertissements"
		cp -f "$JOURNAL/groupes" "$ref"
	fi
	[ "$ok" = 1 ] && etat inchangé
	return 0
}

# sprite de Garian, FX et ombre
s_garian_fx() {
	local c; c="$(cle_stat "$DISC/PROGRAM.108" "$DISC/PROGRAM.002" "$DISC/PROGRAM.007")-$CLE_OUTILS"
	if a_jour "$EMP/garian_fx" "$c" "$ICI/nitrofiles/garian.dss" "$ICI/nitrofiles/fx.bin"; then etat inchangé; return; fi
	python3 "$RACINE/outils/extraction/export_sprites.py" "$DISC/PROGRAM.108" "$DISC/PROGRAM.002" 13348 "$ICI/nitrofiles/garian.dss"
	python3 "$RACINE/outils/extraction/export_fx.py" "$DISC/PROGRAM.007" "$ICI/nitrofiles/fx.bin"
	echo "$c" > "$EMP/garian_fx"
}

# images fixes d'Aru (logos, écran titre DS) : images\*.png -> nitrofiles/titre/*.img (non versionnées)
s_titre() {
	local c; c="$(cle_stat "$RACINE/images")-$CLE_OUTILS"
	if a_jour "$EMP/titre" "$c" "$ICI/nitrofiles/titre"; then etat inchangé; return; fi
	rm -rf "$ICI/nitrofiles/titre"
	python3 "$RACINE/outils/extraction/images_titre.py" "$RACINE/images" "$ICI/nitrofiles/titre"
	echo "$c" > "$EMP/titre"
}

# réglages XML -> include/reglages_*.h, lus à la compilation (titrages ; triches et codes Action Replay : tout à non = jeu
# inchangé ; performances : saut d'images, non = jeu inchangé). En-tête réécrit seulement s'il change.
s_reglages() {
	# triches facultatives : sans cheats.xml (ou sans reglages_cheats.py), pas de reglages_cheats.h et aucune triche (include/triches.h)
	local tr=non ct="" c S=("$ICI/include/reglages_titrages.h" "$ICI/include/reglages_performances.h")
	if [ -f "$CHEATS" ] && [ -f "$RACINE/outils/extraction/reglages_cheats.py" ]; then
		tr=oui; ct="$(cle "$CHEATS")"; S+=("$ICI/include/reglages_cheats.h")
	fi
	# écran du bas facultatif (local) : sans reglages/debug.xml, ou en public, pas de reglages_debug.h et écran vide (include/debug.h)
	local db=non cd="" XD="$RACINE/reglages/debug.xml"
	if [ "$DS_PUBLIC" = 0 ] && [ -f "$XD" ] && [ -f "$RACINE/outils/extraction/reglages_debug.py" ]; then
		db=oui; cd="$(cle "$XD")"; S+=("$ICI/include/reglages_debug.h")
	fi
	c="$(cle "$RACINE/reglages/titrages.xml" "$RACINE/reglages/performances.xml")-$tr$ct-$FAMILLE-$db$cd-$CLE_OUTILS"
	if a_jour "$EMP/reglages" "$c" "${S[@]}"; then etat inchangé; return; fi
	generer_h "$RACINE/outils/extraction/reglages_titrages.py" "$RACINE/reglages/titrages.xml" "$ICI/include/reglages_titrages.h"
	if [ $tr = oui ]; then generer_h "$RACINE/outils/extraction/reglages_cheats.py" "$CHEATS" "$ICI/include/reglages_cheats.h"
	else rm -f "$ICI/include/reglages_cheats.h"; echo "triches : aucune (cheats.xml absent)"; fi
	if [ $db = oui ]; then generer_h "$RACINE/outils/extraction/reglages_debug.py" "$XD" "$ICI/include/reglages_debug.h"
	else rm -f "$ICI/include/reglages_debug.h"; echo "écran du bas : vide (debug.xml absent, public ou sansdebug)"; fi
	generer_h "$RACINE/outils/extraction/reglages_performances.py" "$RACINE/reglages/performances.xml" "$ICI/include/reglages_performances.h"
	echo "$c" > "$EMP/reglages"
}

# Son (docs/son.md) : pilote 68000 de la Saturn (PROGRAM.451) désassemblé (m68k_desassembleur.py, zones de code et routines de
# outils/son/pilote_son_routines.txt) puis traduit en C pour l'ARM7 ; banques d'instruments PROGRAM.484, 486-490 en ADPCM
# (nitrofiles/son), refaites seulement si le convertisseur ou le disque ont changé (forcer : supprimer ds/.empreinte_son).
s_son() {
	local S="$RACINE/outils/son" c e ok=1 R="$RACINE/outils/son/pilote_son_routines.txt"
	# pilote d'un autre disque (Japon : code décalé) : zones et routines reportées par routines_disque.py
	[ -f "$S/pilote_son_routines_$FAMILLE.txt" ] && R="$S/pilote_son_routines_$FAMILLE.txt"
	c="$(cle "$S/m68k_desassembleur.py" "$R" "$S/m68k_traducteur.py")-$(cle_stat "$DISC/PROGRAM.451")"
	if ! a_jour "$EMP/pilote_son" "$c" "$ICI/arm7/source/pilote_son.c"; then
		python3 "$S/m68k_desassembleur.py" "$DISC/PROGRAM.451" "$R" "$EXTRAIT/pilote_son_listing.txt"
		python3 "$S/m68k_traducteur.py" "$EXTRAIT/pilote_son_listing.txt" "$DISC/PROGRAM.451" "$ICI/arm7/source/pilote_son.c"
		echo "$c" > "$EMP/pilote_son"; ok=0
	fi
	e="$(cle "$RACINE/outils/son/exporter_son.py")-$CLE_DISC"
	if [ "$e" != "$(cat "$ICI/.empreinte_son" 2>/dev/null)" ] || [ ! -f "$ICI/nitrofiles/son/banque_486.bin" ] || [ ! -f "$ICI/nitrofiles/son/commune.bin" ]; then
		python3 "$RACINE/outils/son/exporter_son.py" "$DISC" "$ICI/nitrofiles/son"
		echo "$e" > "$ICI/.empreinte_son"; ok=0
	fi
	[ "$ok" = 1 ] && etat inchangé
	return 0
}

# Pistes audio du CD (docs/son.md « CD ») : durées et son des 12 pistes (narrations, générique, native 0), lus sur la piste 2 du
# disque choisi (USA si l'image n'en a pas) -> nitrofiles/cd, include/cd_pistes.h. Forcer : supprimer ds/.empreintes/cd.
s_cd() {
	local c
	c="$(cle "$RACINE/outils/son/exporter_cd.py")-$DISQUE-$(cle_stat "$(dirname "$DISQUE")" -maxdepth 1 -iname '*.bin')"
	if a_jour "$EMP/cd" "$c" "$ICI/include/cd_pistes.h" "$ICI/nitrofiles/cd"; then etat inchangé; return 0; fi
	python3 "$RACINE/outils/son/exporter_cd.py" "$DISQUE" "$DISQUE_US" "$ICI/nitrofiles/cd" "$ICI/include/cd_pistes.h" || return 1
	echo "$c" > "$EMP/cd"
}

# Vidéo du jeu (docs/video.md) : PROGRAM.513 du disque choisi (images Cinepak telles quelles, son mono) -> nitrofiles/video.
s_video() {
	local c
	c="$(cle "$RACINE/outils/video/exporter_video.py" "$RACINE/outils/son/exporter_cd.py")-$(cle_stat "$DISC" -maxdepth 1 -name 'PROGRAM.513')"
	if a_jour "$EMP/video" "$c" "$ICI/nitrofiles/video/513.vid" "$ICI/nitrofiles/video/513.cda"; then etat inchangé; return 0; fi
	python3 "$RACINE/outils/video/exporter_video.py" "$DISC/PROGRAM.513" "$ICI/nitrofiles/video" || return 1
	echo "$c" > "$EMP/video"
}

echo "== Préparation (étapes en parallèle) =="
lancer logique "Logique traduite (SH-2 -> C)" s_logique
lancer salles "Disque, réductions, salles et textures" s_salles
lancer cd "Pistes du CD" s_cd   # aussi pour le viewer : cd_pistes.h est lu par saturn_rt.c
if [ "$MODE" != viewer ]; then   # sprites, effets, titre, son : inutiles au viewer
	lancer garian "Sprite de Garian, FX, ombre" s_garian_fx
	lancer titre "Images du titre" s_titre
	lancer son "Pilote son et banques (ARM7)" s_son
	lancer video "Vidéo (PROGRAM.513)" s_video
fi
lancer reglages "Réglages XML (titrages, triches, debug, performances)" s_reglages
attendre
[ -s "$JOURNAL/avertissements" ] && cat "$JOURNAL/avertissements"

# ---------------------------------------------------------------------------------------------------------------------
# Compilation dans un dossier temporaire (make ne supporte pas les espaces)
# ---------------------------------------------------------------------------------------------------------------------
echo "== Compilation =="
OPTS=()
if [ "$MODE" = viewer ]; then OPTS=(VIEWER=-DVIEWER=1 TARGET=$CIBLE); fi
# Dossier temporaire déplacé (lecteur changé, D: -> F:) : les .d de make gardent les anciens chemins absolus
# (« aucune règle pour fabriquer D:/.../p68_memoire.c ») ; on repart de zéro si la racine Windows du dossier a changé.
OU="$(cygpath -m "$TMP" 2>/dev/null || echo "$TMP")"
if [ -d "$TMP" ] && [ "$(cat "$TMP/.emplacement" 2>/dev/null)" != "$OU" ]; then
	echo "Dossier de construction déplacé : objets effacés, tout est recompilé"
	rm -rf "$TMP"
fi
mkdir -p "$TMP"
echo "$OU" > "$TMP/.emplacement"
# jeu et viewer partagent les objets (logique traduite compilée une fois) ; make ne suit pas VIEWER : main.o et viewer.o refaits
# quand on passe de l'un à l'autre
if [ "$(cat "$TMP/.mode" 2>/dev/null)" != "$MODE" ]; then rm -f "$TMP"/build/main.* "$TMP"/build/viewer.*; fi
echo "$MODE" > "$TMP/.mode"
# make ne suit pas les options de compilation : si celles du Makefile ont changé, les objets sont refaits (pas sur la date du
# Makefile : modifier une autre ligne ne recompile rien)
FLAGS="$( { grep -E '^(CFLAGS|ARCH|ASFLAGS|LDFLAGS|saturn_logique_%)' "$ICI/Makefile"; echo "DIAG=$DIAG"; } | md5sum | cut -d' ' -f1)"
if [ -f "$TMP/.flags" ] && [ "$(cat "$TMP/.flags")" != "$FLAGS" ]; then echo "Options de compilation changées : tout est recompilé"; rm -f "$TMP"/build/*.o "$TMP"/build_modules/*.o; fi
echo "$FLAGS" > "$TMP/.flags"
# sources : copie avec dates conservées (make ne recompile que les fichiers modifiés, objets gardés dans $TMP/build) ;
# données : seulement ce qui a changé (55 Mo de disque ne sont pas recopiés à chaque fois)
rm -rf "$TMP/source" "$TMP/include"
cp -rp "$ICI/Makefile" "$ICI/source" "$ICI/include" "$TMP/"
if [ "$DS_PUBLIC" = 1 ] || [ "$FAMILLE" != us ]; then for e in "${EXTRAS[@]}"; do rm -f "$TMP/$e"; done; fi
synchro "$ICI/nitrofiles" "$TMP/nitrofiles"

travail_arm7() {   # programme ARM7 (son) : son7.elf, mis dans la ROM à la place de l'ARM7 par défaut de calico (ARM7_ELF, Makefile)
	rm -rf "$TMP/arm7/source"; mkdir -p "$TMP/arm7"
	cp -rp "$ICI/arm7/Makefile" "$ICI/arm7/source" "$TMP/arm7/"
	(cd "$TMP/arm7" && make -j"$NPROC")
}
ARM7="ARM7_ELF=$TMP/arm7/son7.elf"
lancer arm7 "Programme ARM7 (son)" travail_arm7
if [ "$MODE" = viewer ]; then
	attendre   # l'ARM7 doit exister avant l'empaquetage de la ROM (viewer : une seule passe make)
	T=$(ms); (cd "$TMP" && make -j"$NPROC" "$ARM7" "${OPTS[@]}" > "$JOURNAL/make.log" 2>&1) || { cat "$JOURNAL/make.log"; exit 1; }
	cp "$TMP/$CIBLE.nds" "$ICI/$CIBLE.nds"   # pas de modules de code (aucune logique du jeu dans le viewer), pas de memoire.md
	printf '  %-46s %s\n' "Code ARM9 et ROM viewer" "$(duree $(( $(ms) - T )))"
	echo "ROM viewer : $ICI/$CIBLE.nds  ($(duree $(( ($(date +%s%N) - DEBUT) / 1000000 ))) au total)"
	exit 0
fi
# code ARM9 seulement jusqu'à l'ELF : la ROM n'est empaquetée qu'une fois, avec les modules
T=$(ms)
(cd "$TMP" && make -j"$NPROC" ARRET_ELF=1 "$ARM7" > "$JOURNAL/make.log" 2>&1) || { cat "$JOURNAL/make.log"; exit 1; }
printf '  %-46s %s\n' "Code ARM9 (make, objets modifiés seulement)" "$(duree $(( $(ms) - T )))"
grep -E 'warning|error' "$JOURNAL/make.log" | head -40 || true

# modules de code (liés à part à l'adresse de leur zone, chargés depuis la ROM, en parallèle)
travail_modules() {
	cp -rp "$ICI/modules" "$ICI/modules.ld" "$ICI/modules.sh" "$TMP/"
	rm -rf "$TMP/nitrofiles/modules"
	bash "$TMP/modules.sh" "$TMP" "$TMP/nitrofiles/modules"
}
lancer modules "Modules de code (liés à leur zone)" travail_modules
attendre   # arm7 et modules
T=$(ms)
rm -f "$TMP/$CIBLE.nds"
(cd "$TMP" && make "$ARM7" > "$JOURNAL/make.log" 2>&1) || { cat "$JOURNAL/make.log"; exit 1; }
cp "$TMP/$CIBLE.nds" "$ICI/$CIBLE.nds"
printf '  %-46s %s\n' "ROM empaquetée" "$(duree $(( $(ms) - T )))"
# carte mémoire de l'édition de liens (ds/DarkSaviorDS.map) ; résumé docs/memoire.md seulement si l'outil local est là
# (outils/diagnostic/carte_memoire.py, facultatif)
if cp "$TMP/build/$CIBLE.map" "$ICI/$CIBLE.map" 2>/dev/null && [ "$DS_PUBLIC" = 0 ] && [ -f "$RACINE/outils/diagnostic/carte_memoire.py" ] && [ -d "$RACINE/docs" ]; then
	python3 "$RACINE/outils/diagnostic/carte_memoire.py" "$ICI/$CIBLE.map" "$RACINE/docs/memoire.md"
fi
echo "ROM : $ICI/$CIBLE.nds  ($(duree $(( ($(date +%s%N) - DEBUT) / 1000000 ))) au total)"
