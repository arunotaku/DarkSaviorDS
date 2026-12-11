// Vidéo du jeu (video.c) : PROGRAM.513 jouée à la place des lecteurs PROGRAM.512 / 531 (saturn_rt.c). docs/video.md
#ifndef VIDEO_H
#define VIDEO_H

#include <stdbool.h>

// Joue la vidéo (fichier VID1) et son son (CDA2) jusqu'au bout ou jusqu'à Start ; faux si le fichier manque (rien n'est fait).
bool video_jouer(const char *chemin, const char *son_chemin);

#endif
