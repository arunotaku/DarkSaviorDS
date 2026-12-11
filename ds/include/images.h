// Images fixes (logos, écran titre DS) : nitro:/titre/<nom>.img, produites par outils/extraction/images_titre.py.
#ifndef IMAGES_H
#define IMAGES_H

#include <nds.h>

// Charge l'image dans le fond texte `couche` (0 ou 1) du moteur principal (principal = true) ou secondaire : carte en base_carte
// x 2 Ko, tuiles en base_tuiles x 16 Ko, palette en entier (16 ou 256 couleurs). La banque VRAM du fond doit déjà être donnée à ce
// moteur ; le fond n'est pas allumé (DISPCNT : à l'appelant). Renvoie false si le fichier manque ou est illisible.
bool image_afficher(const char *chemin, bool principal, int couche, int base_carte, int base_tuiles);

// Logos du démarrage : CLIMAX en haut, SEGA en bas, 2 secondes, puis écrans noirs et VRAM utilisée remise à zéro.
// Les écrans restent blancs à la fin, jusqu'à logos_blanc_lever (titre_dessiner) ou logos_blanc_fin.
void logos_afficher(void);
void logos_blanc_lever(void);   // à chaque image du titre : fondu du blanc vers l'image, une fois le titre en place
void titre_fondu_noir(void);    // sortie du titre : fondu vers le noir des deux écrans, noir tenu jusqu'à l'ouverture du jeu
void logos_blanc_fin(void);     // écrans rendus tout de suite (titre quitté)

// Écran GAME OVER (GO.png) : fondu vers le noir, fondu vers l'image, image tenue, fondu vers le blanc (le titre en sort) ; appelé par la reprise 0x0601E258 (saturn_rt.c).
void gameover_afficher(void);

#endif
