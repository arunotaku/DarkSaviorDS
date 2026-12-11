// Feux d'artifice du fond PROGRAM.445 (011_06, 056_07), côté DS : bouquets de 256 étincelles déplacées, projetées et dessinées
// par notre code (ds/source/feux.c) à la place de trois routines du module, services DS (MODULE_SERVICES du générateur, appelés
// par saturn_service de saturn_rt.c). Écrit depuis ce que font ces routines (docs/modules_a_la_demande.md « Feux d'artifice ») :
// même RAM relue ensuite par le jeu et par le rendu, r8-r15 inchangés ; ni la pile ni les registres de travail du jeu.
#ifndef FEUX_H
#define FEUX_H

#include <stdint.h>

// Bloc de 256 carrés laissé non écrit dans le tampon de commandes VDP1 : sa première commande porte cette marque en +2 (champ de
// lien, inutilisé par le jeu : 0) et l'adresse des points projetés en +0xC. Le rendu (rendu.c dessiner_chaine_vdp1) dessine
// alors les carrés depuis les points.
#define FEUX_BLOC 0xF445u

void feux_deplacer(void);    // 0x2617A4 : r4 = pas ; déplacement des 256 étincelles du bouquet courant, puis projection
void feux_projeter(void);    // 0x261190 : r4 = points projetés (6 octets), r5 = positions (12 octets), r6 = nombre
void feux_polygones(void);   // 0x26183C : r4 = couleur (16 bits bas) ; carrés du bouquet courant à la suite du tampon

#endif
