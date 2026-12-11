// Journal de performance par salle (allégé : une salle en RAM, écrite à sa sortie)
// : pire temps et moyenne de la logique (jeu, fenêtres, partie VDP2), du rendu 3D et de l'afficheur VDP2
// (dont n0_convertir), salle par salle ; L+R+Select ajoute le tableau à fat:/perf.txt. Interrupteur : systemes.h (PERF_JOURNAL).
#ifndef PERF_H
#define PERF_H

#include <stdbool.h>
#include <stdint.h>
#include "systemes.h"

#if PERF_JOURNAL
#define PERF 1
extern uint32_t perf_liste;             // ticks passés à faire la liste VDP1 (liste_vdp1.c) pendant l'image de logique
extern uint32_t perf_fenetres;          // ticks passés dans fenetres_service pendant l'image (remis à 0 par perf_logique)
extern uint32_t perf_n0, perf_n0_nb;    // ticks et nombre de n0_convertir pendant l'image (remis à 0 par perf_affichage)
// Afficheur VDP2 par partie (fil « Réduire le coût de l'afficheur RBG0 ») : ticks de chaque partie de
// vdp2_rendu_vblank (remis à 0 par perf_affichage)
enum { V2_BAS, V2_PAL, V2_CHARG, V2_N1, V2_N0, V2_LIG, V2_FIN, V2_PARTIES };
extern uint32_t perf_v2[V2_PARTIES];
void perf_logique(uint32_t log, uint32_t v2jeu, bool chargement);   // image de logique : temps total, partie VDP2 du jeu
// Rendu par partie (piste R1) : ticks du décor, des acteurs (modèles et sprites), des FX et de Garian, de la fin
// (faces « fond », transparentes, polygones VDP1) ; blocs de décor vus sur le total ; polygones dans la RAM du moteur 3D.
enum { R_DECOR, R_ACTEURS, R_FX, R_FIN, R_PARTIES };
extern uint32_t perf_r[R_PARTIES], perf_r_blocs, perf_r_blocs_vus, perf_r_quads;   // quads opaques envoyés au moteur 3D
// Attente du moteur géométrique (F0, recherche_perf/PLAN.md) : ticks passés par le processeur, pendant le rendu, à attendre que la
// FIFO des commandes 3D (pleine) redescende sous la moitié (perf_r_gx), puis, après la dernière commande, que le moteur ait fini
// (perf_r_gx_fin). Grand gx : le moteur 3D limite, pas le processeur. Ligne `ren`, colonne `gx`.
extern uint32_t perf_r_gx, perf_r_gx_fin;
extern uint32_t perf_r_cel, perf_r_cel_vue;   // G2 (rendu.c) : faces classées par la tâche des cellules dans l'image ; 1 si l'image a pris les masques : ligne ren, colonne cel
extern uint32_t perf_r_poses;   // poses du décor calculées dans l'image (rendu.c, poses paresseuses) : ligne ren, colonne poses
// Audit RAM (docs/ram.md) : faces semi-transparentes demandées par image, comptées avant la limite
// TRANSP_MAX de rendu.c (moyenne/max par salle, ligne `ren`) ; cache disque de libfat choisi au démarrage et lancement (en-tête).
extern uint32_t perf_r_transp;
// Acteurs dessinés un cran ou plus vers l'oeil dans une pile d'acteurs (rendu.c piles_ranger) : moyenne/max par salle, ligne `ren`.
extern uint32_t perf_r_rang;
extern unsigned perf_cache_pages;
extern uint32_t perf_textures_groupe;
extern uint32_t saturn_non_alignes;   // F3b (OPTI_RAM_MOTS, saturn_rt.c) : accès 16 / 32 bits non alignés à la RAM vus (0 attendu)
extern uint32_t saturn_autotest_erreurs, saturn_autotest_n;   // F3b : autotest du rangement en mots après saturn_init (0 erreur)
extern uint32_t perf_pixels_max;   // plus grande demande à pixels_ram (sprites.c : image, FX) depuis le démarrage, refusées comprises   // textures du groupe en cours (salle.c nb_cache, contre NB_TEXTURES_MAX)
extern const char *perf_lancement;
void perf_rendu(uint32_t ren, uint32_t polys);                      // image de rendu 3D
void perf_affichage(uint32_t aff);                                  // afficheur VDP2 (chaque image)
// Image entière (audit, F5) : total = du retour vertical à l'attente suivante (travail d'après retour vertical,
// logique ou rendu, écran du bas) ; vbl = travail d'après retour vertical (afficheur VDP2 compris). Images comptées par tranche de
// durée ; image de chargement ignorée.
void perf_image(bool logique, uint32_t total, uint32_t vbl, bool chargement);
void perf_saut(void);   // saut d'images (reglages/performances.xml) : image du jeu sans rendu, ligne « tranches »
void perf_ecrire(void);                                             // ajoute le tableau à fat:/perf.txt
void perf_profil_image(void);   // début d'une image de logique : profil (PERF_PROFIL, systemes.h)
void perf_vide(uint32_t a);   // appel vide (saturn_service, branche par défaut) : mouchard, ligne « vides » de perf.txt
// Image de chargement par partie (fil « Éviter le rechargement complet entre salles d'une même carte ») : ticks de
// saturn_image (jeu, entrée de salle 0x0600DAFA comprise) et de chaque étape de charger (main.c) ; remis à 0 par perf_logique.
enum { CH_JEU, CH_LIBERER, CH_DSV, CH_ACTEURS, CH_RENDU, CH_RESTE, CH_PARTIES };
extern uint32_t perf_ch[CH_PARTIES];
void perf_attente(uint32_t images);   // images de rendu sautées après le chargement (salle_prete : textures en VRAM)
// Écritures des banques A, B, F (palettes et copies au retour vertical, salle.c) : ligne où chacune finit (fil
// « Supprimer les lignes noires du fondu blanc », gardé dans le journal permanent). t0 = cpuGetTiming()
// avant l'écriture ; palette vrai : salle_palette, faux : copie de lignes (banques A et B en LCD).
void perf_vram(uint32_t t0, bool palette);
// Image de logique la plus lente de la salle (fil « Corriger le FX manquant de l'explosion Bilanium », permanent) :
// ticks et appels des services de la DS qui peuvent bloquer dans une image de jeu : lectures du disque (lire_en_ram), fichiers
// vers la RAM son (son_charger), lectures de la RAM son (son_lire : boucle 0x2903AC sur la boîte aux lettres du pilote).
// Remis à 0 par perf_logique ; ligne « lent » de perf.txt (docs/performance.md §4).
// L_OUVRIR : fopen des fichiers de nitro:/ (GFS, RAM son, banques, pages rendues), hors de disque et son_fichier :
// 055_00 (mesures d'Aru, fil « Saccade de l'océan au générique ») : ouvrir 36-39 ms + son_fichier 53-68 ms (docs/son.md).
enum { L_DISQUE, L_SON_FICHIER, L_SON_LIRE, L_OUVRIR, L_PARTIES };
extern uint32_t perf_lent[L_PARTIES], perf_lent_n[L_PARTIES];
#define PERF_LENT_DEBUT uint32_t perf_t0_ = cpuGetTiming()
#define PERF_LENT_FIN(k) do { perf_lent[k] += cpuGetTiming() - perf_t0_; perf_lent_n[k]++; } while (0)
#else
#define PERF 0
#define PERF_LENT_DEBUT do {} while (0)
#define PERF_LENT_FIN(k) do {} while (0)
#endif

#endif
