// Afficheur VDP2 (vdp2_rendu.c) : RBG0 sur le BG2 de l'écran du haut.
#ifndef VDP2_RENDU_H
#define VDP2_RENDU_H

#include <stdint.h>
#include <stdbool.h>
#include "systemes.h"

void vdp2_rendu_init(void);
void vdp2_rendu_vblank(void);
void vdp2_rendu_palette_bas(void);   // juste après swiWaitForVBlank : palette du NBG0 du bas, si elle a changé
void vdp2_rendu_carte_bas(void);     // après carnet_palette : carte du NBG0 du bas qui attendait sa palette
void vdp2_rendu_noir_tenir(void);    // luminosité à -16 (posée par l'appelant) tenue jusqu'à la fin du 1er fondu du jeu (sortie du titre)
void vdp2_rendu_noir_chargement(void);   // noir tout de suite, tenu : salle pas préparée chargée sans fondu du jeu (main.c)
void vdp2_rendu_ouverture(void);         // 1re image de la salle après vdp2_rendu_noir_chargement : ouverture (vblank_irq)
void vdp2_rendu_geler(bool gel);         // salle entrée pendant une fermeture de fondu : afficheur VDP2 gardé jusqu'au noir (main.c)
void vdp2_rendu_video(bool oui);   // vidéo (video.c) : écran principal laissé à la vidéo ; à la fin, VDP2 reconverti en entier
void vdp2_rendu_lum_externe(void);   // luminosité posée à la main (images.c) : vblank_irq ne la touche plus avant le prochain fondu du jeu
void manette_vblank(void);   // main.c : manette mise en file à chaque retour vertical (appelée par vblank_irq)
extern volatile uint32_t vdp2_retours;   // retours verticaux depuis le démarrage (vblank_irq) : tranche de main.c
bool vdp2_n1_seul(void);   // NBG1 montré sans RBG0 (FX du Bilanium) : cadence de main.c
extern int vdp2_tuiles_manquantes;   // fois où une fenêtre de 1024 tuiles a débordé (caractères affichés transparents)
#if CAPTURE_RAM
void vdp2_rendu_compteurs(int32_t c[8]);   // n0_nb, N0_CASES, n1_nb, tuiles RBG0 A et B, manquantes, débordements, NBG0 montré
#endif

#endif
