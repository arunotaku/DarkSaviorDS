// Système de fenêtres du jeu (PROGRAM.004) hors carnet : gestionnaire d'image, composition du calque NBG0 et aiguillage de
// chaque fenêtre vers un écran de la DS (fenetres.c). docs/fenetres.md
#ifndef FENETRES_H
#define FENETRES_H

#include <stdbool.h>
#include <stdint.h>
#include "systemes.h"

// Zone d'une fenêtre dans la carte NBG0 (cases de 8 x 8 px) et sa place sur l'écran DS (dx, dy en cases ; -1 : place Saturn
// ramenée dans l'écran).
// remplace : 0, ou n° d'une table de cases qui remplace la carte du jeu sur ses cases (fenetres_remplacer).
typedef struct {
	int x, y, l, h, dx, dy, remplace;
} Fenetre_rect;

bool fenetres_service(uint32_t a);   // routine du système de fenêtres rendue par la DS ; false si `a` n'en est pas une
int fenetres_haut(Fenetre_rect *r, int max);   // zones des fenêtres montrées à afficher en haut, dans l'ordre de la liste
int fenetres_bas(Fenetre_rect *r, int max);    // zones des fenêtres montrées à afficher en bas (barre de vie, timer)
bool fenetres_fondu(void);   // fondu des fenêtres en cours ou ratio tenu jusqu'à 0x293FDC (CCRNA varié par 0x293F14 -> 0x29E318)
bool fenetres_page_sauvegarde(void);   // écran des slots (pages A6xx, oiseau noir) montré : affiché comme une fenêtre, pas par le carnet
bool fenetres_page_portrait(void);      // pages F090-F09F : portrait de dialogue, montré par sa zone, jamais par le carnet
void fenetres_remplacer(int remplace, uint32_t sx, uint32_t sy, uint16_t *brut);   // case (sx, sy) d'une zone `remplace`
bool fenetres_combat_en_haut(void);    // une inscription de combat réglée en haut (ecran 1 ou 2, titrages.xml) : réserve du NBG0 en combat

#endif
