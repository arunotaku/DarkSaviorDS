// Écran titre PROGRAM.506 traduit : services de la DS pour le module. titre.c, docs/titre.md
#ifndef TITRE_H
#define TITRE_H

#include <stdbool.h>
#include <stdint.h>
#include "fenetres.h"

void titre_bios(void);              // vecteurs du BIOS Saturn (interruptions, BUP) avant d'appeler le module
void titre_image(void);             // interruptions d'une image Saturn (saturn_attente) : DMA, fin et début du retour vertical
void credits_debut(void);           // générique PROGRAM.505 (native 0x0027DB28) : BIOS et interruptions avant le module
void credits_fin(void);             // après le module
bool credits_actif(void);
void credits_image(void);           // interruptions d'une image Saturn pour le générique (saturn_attente)
bool titre_service(uint32_t a);     // saturn_service : fonctions du BIOS, manettes, menu des sauvegardes ; false = autre adresse

// titre_ecran.c : écrans pendant le titre (DS.png en haut, menu 3D en bas) et VDP1 du titre
void titre_debut(void);             // avant le module (saturn_rt.c) : écrans inversés, DS.png, copie VDP1 vide
void titre_fin(void);               // après le module : écrans rendus comme avant
bool titre_ecran_actif(void);
void titre_vdp1_ecrire(uint32_t a, uint32_t v, int taille);   // écriture du jeu dans la VRAM VDP1 pendant le titre
void titre_dessiner(void);
// Menu des sauvegardes sur DS (demande d'Aru) : Load < > Begin < > Erase, puis les 3 slots. Le BG1 du menu descend de
// TITRE_DECALAGE_Y px pour décoller les boutons du haut de l'écran (vdp2_rendu.c, stylet de titre_ecran.c).
#define TITRE_DECALAGE_Y 5
enum { TITRE_LOAD, TITRE_BEGIN, TITRE_ERASE };
int titre_choix(void);              // bouton choisi sur DS (TITRE_LOAD...), titre.c
int titre_fenetres(Fenetre_rect *r, int max);   // menu des sauvegardes : fenêtres NBG0 et leur place sur l'écran du bas (vdp2_rendu.c)
uint16_t titre_tactile(void);   // touches Saturn ajoutées au pad par le stylet sur le menu (une image de logique)          // une image : table de commandes VDP1 -> moteur 3D (main.c)

#endif
