// Son côté ARM9 (son.c) : RAM son de la Saturn partagée avec le pilote 68000 traduit de l'ARM7. docs/son.md
#ifndef SON_H
#define SON_H

#include <stdint.h>
#include <stdbool.h>

bool son_init(void);                              // main.c, au démarrage
uint32_t son_charger(uint32_t n, uint32_t dest);  // GFS vers la RAM son (saturn_rt.c)
// Piste audio du CD (0x0600321C, saturn_rt.c) : narrations de la légende ; son_cd_avancer remplit l'anneau (main.c, 0x0600319C)
void son_cd_jouer(uint32_t piste);
void son_cd_arreter(void);
void son_cd_avancer(void);
bool son_flux_jouer(const char *chemin);   // fichier CDA2 sur le même canal (son de la vidéo, video.c)
uint32_t son_flux_lu(void);                // échantillons joués depuis le départ (0 : rien ne joue)

#endif
