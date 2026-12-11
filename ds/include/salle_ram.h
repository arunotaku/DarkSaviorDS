// Salle construite depuis la carte en RAM Saturn (salle_ram.c).
#ifndef SALLE_RAM_H
#define SALLE_RAM_H
#include <nds.h>
#include <stdint.h>
#include "salle.h"
#include "saturn_rt.h"

// Salle n de la carte en RAM d'après sa table (objets du décor, acteurs) et la table des types, lues comme 0x06017894 :
// construite dans b (max octets) dans la forme d'un fichier DSV2 sans pixels, *taille = octets utilisés ; carte = n° de
// fichier - 8 (animations de textures). Renvoie SALLE_OK, SALLE_MEMOIRE (b trop petit) ou
// SALLE_FORMAT (coordonnées hors limites).
int salle_ram_construire(uint8_t *b, uint32_t max, int carte, int salle, uint32_t *taille);
// Faces posées du décor de la salle n de la carte en RAM : la plus grosse salle d'un groupe est construite d'abord (salle.c).
int salle_ram_faces(int salle);
// Octets du tampon utilisés au plus haut par la dernière construction, travail compris (diagnostic).
extern int salle_ram_pic;
// Faces du décor supprimées ou raccourcies (faces cachées découpées) par la dernière construction (diagnostic).
extern int salle_ram_decoupees;
// Faces superposées découpées au même contour (decouper_groupe) : morceaux faits, groupes laissés entiers (dernière construction).
extern int salle_ram_morceaux, salle_ram_groupes_entiers, salle_ram_groupes_contour;   // contour : decouper_contour
// Triangles des coins ouverts cousus (coins_coudre) par la dernière construction.
extern int salle_ram_coutures;
// Texture n° numero de la carte (fichier PROGRAM.fichier) sans pixel de couleur 0 : peinte entièrement par le VDP1 (salle.c).
bool salle_texture_opaque(int fichier, int numero);
// Ferme le fichier de la carte ouvert par salle_texture_opaque (après la construction des salles d'un groupe).
void salle_textures_fermer(void);

// Posés à chaque entrée de salle du jeu (0x0601786C, salle_ram_entree_debut / fin) : nombre d'entrées, salle dans la carte (son R0).
extern uint32_t salle_ram_entrees;   // posés par salle_ram_entree_debut / fin (saturn_rt.c)
extern int salle_ram_salle;
// Salle globale réellement entrée : entrée 0x06020348 + 8 g pointée par r14 à l'appel (0x0600DC6E). Peut différer de
// 0x060FDD40 : 0x0601C6C2 remplace 81 (020_00) par 93 (020_02, pont de 13 plateformes en décor) selon le déroulement.
extern int salle_ram_globale;

#endif
