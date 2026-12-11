// Carnet de Garian (touche X) : écrans du « système » PROGRAM.004 affichés sur l'écran du bas (carnet.c).
#ifndef CARNET_H
#define CARNET_H

#include <nds.h>

void carnet_palette(void); // en tout premier après swiWaitForVBlank, avec vdp2_rendu_palette_bas : seule écriture de la VRAM H du carnet
void carnet_image(void);   // à chaque image d'écran, pendant le retour vertical (après carnet_palette) : affiche la fenêtre du carnet tant qu'il est ouvert, rend l'écran du bas sinon

void carnet_toucher(u32 held, u32 down);   // à chaque image d'écran : appui et glisser du stylet sur la grille d'objets (carnet ouvert)
bool carnet_systeme_actif(void);           // page du système montrée par le jeu (le carnet l'ouvre à l'image suivante)
bool carnet_ouvert(void);                   // fenêtre du carnet montrée sur l'écran du bas (le NBG0 n'est alors pas montré en haut)
u32 carnet_pad(void);                      // à chaque image de logique : choix ou défilement écrits dans la page, A si case déjà choisie

#endif
