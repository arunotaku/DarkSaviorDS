// Interrupteurs du portage (1 = actif, 0 = absent à la compilation). Un doute sur une régression : passer l'interrupteur à 0,
// reconstruire, comparer. Liste et effet : docs/debug.md « Interrupteurs ».
#ifndef SYSTEMES_H
#define SYSTEMES_H

// Diagnostic local (PERF_JOURNAL, CAPTURE_RAM) : 0 dans la ROM publique ; construire.sh les met à 1 (variable DIAG, aussi pour les
// modules) quand les outils qui les lisent sont là (outils/diagnostic), jamais avec « construire.bat public ».

// Journal de performance par salle (perf.c), permanent : salle en cours ajoutée à fat:/perf.txt à la sortie et par L+R+Select,
// sans fprintf. Lecture : docs/performance.md §4
#ifndef PERF_JOURNAL
#define PERF_JOURNAL 0
#endif

// perf.txt complet (toutes les lignes de détail à chaque salle, comme avant) : 1. À 0, une ligne par salle, les alertes et les
// lignes qui passent leur seuil (perf.c). docs/debug.md « perf.txt »
#define PERF_DETAIL 0

// Profil par échantillons dans perf.txt (perf.c, outils/diagnostic/profil_ds.py) : 0 absent ; 1 dernière image de logique lente
// (chargement, bascule dans un groupe de salles, plus de 40 ms) écrite par L+R+Select ; 2 toute la salle (rendu et attente compris)
// écrite à sa sortie. 4 à 8 Ko de RAM : seulement pour une mesure. docs/debug.md « Profil »
#define PERF_PROFIL 0

// Construction des salles sur la DS (salle_ram.c) quand le fichier de salle fait au construire manque ou que son empreinte diffère
// (le jeu a changé les données de la carte). À 0 : code retiré de la ROM (~15 Ko de code + 2,6 Ko, soit ~18 Ko de RAM rendus au tas),
// une salle sans fichier valable n'est pas affichée (alerte « secours » de perf.txt, avec la cause). Le vérificateur (PC) la garde.
// docs/chargeur_de_salle.md §9
#define SALLE_SECOURS 0

// Rejets de la projection du jeu (rendu.c) : objets dont le centre sort de l'écran Saturn et faces dont un sommet sort des bornes
// du jeu, sautés comme sur Saturn (0x06013E7A, 0x06017518, 0x06019020). À 0 : la DS dessine tout ce que voit sa pyramide (mur de
// l'ascenseur de 048_05 devant la caméra). docs/donnees_jeu.md « Rejets de la projection »
#define REJETS_SATURN 1

// Capture de l'état (saturn_rt.c) : L+R+Select écrit sur la SD la RAM Saturn haute et basse, les registres, la CRAM et la VRAM VDP2
// telles que la DS les voit (fat:/ds_*.bin, octet pour octet comme les dumps Ymir), plus les compteurs de tuiles de l'afficheur.
// Écrit sans tampon depuis les tableaux existants : pas de RAM en plus (~1 Ko de code). docs/debug.md
#ifndef CAPTURE_RAM
#define CAPTURE_RAM 0
#endif

// Optimisations de performance : intégrées au code sans interrupteur (docs/performance.md §2). Une nouvelle optimisation à mesurer
// prend un interrupteur OPTI_* le temps de la mesure (ROM de comparaison : construire.sh MESURE=-DOPTI_...=0), retiré ensuite.
// Aucune en mesure (gardées le 06/12 et intégrées : docs/performance.md §2, decompilation/recherche_perf/PLAN.md §3b).

// Mode de compilation, pas une mesure. F3b : RAM Saturn (saturn_hi / saturn_lo, pages rendues) rangée en mots natifs de la DS :
// octet a en (a ^ 3), demi-mot en (a ^ 2), mot = un LDR / STR (saturn_ram.h, saturn_rt.c ; registres, VRAM et CRAM VDP2 restent en ordre Saturn). Changer ici seulement :
// modules.sh ne reçoit pas MESURE, et un module compilé avec l'autre rangement que l'ELF ne se lie pas (saturn_hi / saturn_mots_hi).
// Outils du PC qui compilent le code DS sur une RAM en ordre Saturn : -DOPTI_RAM_MOTS=0. decompilation/recherche_perf/f3b
#ifndef OPTI_RAM_MOTS
#define OPTI_RAM_MOTS 1
#endif

#endif
