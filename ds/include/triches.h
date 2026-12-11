// Triches et codes Action Replay (facultatifs) : include/reglages_cheats.h, généré par construire.sh depuis cheats.xml quand il
// est là (outils/commun/chemins.sh, CHEATS). Sans lui : aucune triche, jeu inchangé.
#ifndef TRICHES_H
#define TRICHES_H

#if __has_include("reglages_cheats.h")
#include "reglages_cheats.h"
#else
#define CHEAT_SAUVEGARDE_INSTANTANEE 0
#define CHEAT_OBJETS_CARNET 0
#define CHEAT_SUPER_SAUT 0
#define CHEAT_MODE_CLIP 0
#define CHEAT_WAGONNET 0
static inline void action_replay(void) {}
#endif

#endif
