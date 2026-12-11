// Rendu 3D de l'écran du haut : décor de la salle et acteurs, avec la caméra du jeu lue en RAM Saturn.
#ifndef RENDU_H
#define RENDU_H

#include "salle.h"
#include "acteurs.h"
#include "sprites.h"

typedef struct {
	s32 cible[3];         // point visé si la RAM du jeu n'a pas encore de caméra (secours), unités du jeu, repère DS
} Camera;

// Personnage dessiné en sprite : position en unités du jeu (x et z échangés comme les quads).
typedef struct {
	Sprites *sprites;
	int image;
	s32 x, y, z;
	bool miroir;
	bool visible;         // false : le jeu le cache (test de 0x06018E50)
	u32 objet_ram;        // 0 : image `image` de `sprites` ; sinon objet dessiné depuis la RAM Saturn comme les PNJ (fichier d'un autre objet)
	bool repli_dss;       // objet_ram avec le fichier d'un autre objet : image courante de garian.dss tant que sa case n'est pas servie
} Personnage;

typedef struct {
	const Personnage *personnage;   // NULL : aucun
	bool fx;                        // dessine la file des FX VDP1 (ombres, flammes... : fx.bin chargé), sinon rien
	bool reperes;         // dessine un repère à la place des acteurs sans modèle et des zones de passage
} OptionsRendu;

void rendu_init(void);
// Fond de la 3D transparent (VDP2 affiché dessous, vdp2_rendu.c) ou couleur unie habituelle.
void rendu_fond_transparent(bool oui);
void rendu_fond_couleur(u16 c);
// Boîtes englobantes des blocs du décor, pour le BoxTest ; à appeler après chaque chargement de salle.
void rendu_salle(const Salle *s);
// Dessine une image ; renvoie le nombre de polygones envoyés au moteur 3D.
int rendu_image(const Salle *s, const Acteurs *a, const Camera *c, const OptionsRendu *o);   // sans glFlush : rendu_echanger
// Fin de la scène : montrée au prochain retour vertical. Profondeur en z (faces « fond » à profondeur constante), ordre des quads
// transparents conservé.
static inline void rendu_echanger(void) { glFlush(GL_TRANS_MANUALSORT); }
// Commandes VDP1 d'un module de fond, dessinées depuis la RAM Saturn (rendu.c) : adresse et nombre, notés par la copie du
// module vers la VRAM VDP1 (service_feux.h), remis à 0 par rendu_salle.
extern u32 rendu_vdp1_src, rendu_vdp1_nb;
// Les mêmes servent aux sprites VDP1 de PROGRAM.497 (roses, service 0x261400 de saturn_rt.c), dessinés par-dessus tout tant que *0x2FBA08 > 0.
// Objet o (RAM Saturn) gardé par la projection du jeu (0x06013E7A / 0x06017518 : centre dans l'écran Saturn), avec la caméra du
// jeu en RAM (lv_objet_a_lecran, liste_vdp1.c) : bit 0x10 de +0xB, lu par l'opcode de script 0xA4.
bool rendu_objet_a_lecran(u32 o);
// Focale 0x060DE010 relevée à chaque image du jeu par l'affichage des objets 0x06018E1C (rendu_liste_objets_debut, accroche du
// générateur). Plus lue : la liste VDP1 (liste_vdp1.c) est projetée par le jeu pendant la logique, rendu_image ne projette rien.
extern s32 rendu_focale_image;

#endif
