// Écran du bas (facultatif) : include/reglages_debug.h, généré par construire.sh depuis reglages/debug.xml quand il est là
// (jamais avec « construire.bat public »). Sans lui : écran du bas vide.
#ifndef DEBUG_H
#define DEBUG_H

#if __has_include("reglages_debug.h")
#include "reglages_debug.h"
#else
#define ECRAN_FPS 0     // ligne 0 : images par seconde et RAM libre
#define ECRAN_SALLE 0   // ligne 1 : salle en cours (CCC_SS_pX) et alerte PILE
#endif
#define ECRAN_BAS (ECRAN_FPS || ECRAN_SALLE)   // compteur d'une seconde (main.c)

#endif
