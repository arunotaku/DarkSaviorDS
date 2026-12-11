// Sauvegardes DS : mémoire de sauvegarde Saturn (bibliothèque BUP du BIOS) sur la carte SD. sauvegarde.c, docs/sauvegarde.md
#ifndef SAUVEGARDE_H
#define SAUVEGARDE_H

#include <nds.h>

void sauvegarde_init(int argc, char **argv);   // après nitroFSInit : monte la SD, lit le fichier (s'il existe)
void sauvegarde_bios(void);                    // vecteur BUP_Init du BIOS Saturn (*0x06000358)
bool sauvegarde_service(u32 adresse);          // saturn_service : fonctions de la bibliothèque BUP ; false = autre adresse
// Sauvegarde instantanée (decompilation/outils/cheats.xml) : main.c. Accroches dans le code traduit : saturn_rt.h (sauvegarde_instantanee_*).
void sauvegarde_instantanee_demander(void);    // R relâché
void sauvegarde_instantanee_oublier(void);     // après chaque image du jeu : demande non prise = perdue

#endif
