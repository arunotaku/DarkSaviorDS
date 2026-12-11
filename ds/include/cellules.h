// G2 : faces du décor classées pour toute une boîte d'yeux (« cellule »), calculées en jeu par
// morceaux (rendu.c), sans données dans la ROM. Pour chaque oeil de la boîte, avec la caméra (matrice, focale) de la cellule :
//  - SAUTER : face refusée par la règle du jeu (point_garde, rendu.c) pour tout oeil, ou face opaque hors d'un des 4 bords de
//    l'écran DS pour tout oeil (aucun point à l'écran) ;
//  - ENVOYER : face gardée par la règle du jeu (ses 4 sommets) pour tout oeil : envoyée sans test ;
//  - TESTER : comme aujourd'hui.
// Conditions linéaires suffisantes en entiers 64 bits (bornes exactes des formes linéaires sur la boîte), jamais d'à-peu-près :
// recherche_perf/g2/RAPPORT.md, vérifié hors DS par recherche_perf/g2/verifier_cellules.c.
#ifndef CELLULES_H
#define CELLULES_H

#include "salle.h"

// Formes linéaires : 0 Z, 1 X, 2 Y (règle du jeu, sur P - oeil) ; 3-6 conditions combinées ; 7-10 bords de l'écran (sur les
// sommets << echelle) ; voir cellules.c.
#define CEL_FORMES 11

typedef struct {
	s32 prof[3], vm0[3], vm1[3], f;   // vue de l'image (rendu.c prof, vue_m[0], vue_m[1], rejet_f)
	int e;                            // échelle de la salle
	s32 lo[3], hi[3];                 // boîte des yeux (unités du jeu, repère DS), bornes comprises
	s64 c[CEL_FORMES][3];             // coefficients des formes
	s64 emin[CEL_FORMES], emax[CEL_FORMES];   // bornes de c . oeil sur la boîte (formes 7-10 : oeil << e)
	s64 los[3], his[3], emax_zs;      // lo << e, hi << e, emax[0] << e (bords de l'écran, un sommet)
} CelVue;

// Masques d'un bloc de SALLE_BLOC faces : bit i = face debut + i.
typedef struct {
	u32 visiter;     // ENVOYER ou TESTER
	u32 sans_test;   // ENVOYER
} CelMasque;

// Prépare la vue de la cellule (prof, vm0, vm1, f de l'image ; boîte des yeux lo..hi).
void cel_preparer(CelVue *v, const s32 prof[3], const s32 vm0[3], const s32 vm1[3], s32 f, int e, const s32 lo[3], const s32 hi[3]);

// Classe les faces du bloc b (faces b * SALLE_BLOC .. + n - 1 de s->decor). boite : boîte du bloc (salle.c), NULL si aucune ;
// marge : plus grand écart de rang (rendu.c rangs, << e) par axe, la boîte de salle.c comptant les rangs. *bg_possible : le
// bloc peut être « entier » (rendu.c bloc_garde) pour un oeil de la boîte. Renvoie le nombre de faces lues (travail).
int cel_classer_bloc(const CelVue *v, const Salle *s, int b, int n, const SalleBoite *boite, const s32 marge[3], CelMasque *m,
                     bool *bg_possible);

#endif
