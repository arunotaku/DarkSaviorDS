// Fenêtre de texte du jeu (dialogues des PNJ, panneaux, objets ramassés) sur l'écran du bas. La logique est celle du jeu
// (PROGRAM.004 : automate des messages, fenêtre, manette, Oui/Non, mise en page) ; ce module reporte son bitmap en 1 = 1 directement
// dans la VRAM du bas (sans copie en RAM) et ajoute
// la flèche de suite et le menu Oui/Non de la DS. Police de script : réglages DS (contour, écarts). docs/dialogues.md
#ifndef DIALOGUE_H
#define DIALOGUE_H

#include <stdbool.h>
#include <stdint.h>

void dialogue_init(void);            // après consoleDemoInit : fond de la fenêtre (BG3 de l'écran du bas, bitmap 8 bits)
bool dialogue_service(uint32_t a);   // interne de la fenêtre appelé hors carnet : exécuté en mode système ; false sinon
bool dialogue_appel(uint32_t a);     // accroches CALL_F (saturn_rt.h) : lettre 0x2A2CF0, point 0x2A1470, effacement 0x2A12F0,
                                     // défilement 0x2947D0 ; true si fait ici
void dialogue_image(void);           // après saturn_image : palette, apparition, flèche ou Oui/Non changé
bool dialogue_actif(void);           // message ouvert (0x002FB03D)

#endif
