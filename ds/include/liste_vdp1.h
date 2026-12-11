// Liste VDP1 de l'image, refaite sur DS comme le jeu la fait (liste_vdp1.c) : faces des modèles et du décor (0x06019020 et sa
// moitié esclave 0x06018F80), sprites des objets (0x0601936E, code du jeu traduit), file des effets (0x060194B4), puis tri par
// clé (0x0600DDDC). rendu.c dessine les commandes dans l'ordre du tri, comme le VDP1. docs/rendu.md
#ifndef LISTE_VDP1_H
#define LISTE_VDP1_H

#include <stdbool.h>
#include <stdint.h>

// Places du jeu : 767 commandes pour le SH-2 maître (faces du 1er maillage, sprites, effets), 255 pour l'esclave (2e maillage) :
// liste pleine quand le curseur des clés vaut 0x...6FE (0x06019254, 0x060192D0, 0x060194B4).
#define LV_MAITRE_MAX 767
#define LV_ESCLAVE_MAX 255
#define LV_MAX (LV_MAITRE_MAX + LV_ESCLAVE_MAX)
#define LV_FX_MAX 64   // file 0x060E8F00 : 0x800 octets de 32 jusqu'à la liste 0x060E9700

enum { LV_FACE, LV_SPRITE, LV_FX };

// Une commande : coins A, B, C, D en points de l'écran Saturn (origine au centre ; sprite et effet : A et C seulement).
typedef struct {
	int16_t x[4], y[4];
	uint16_t g[4];        // couleurs de Gouraud du jeu (15 bits, 16 = neutre par composante) ; sans effet si pmod n'a pas le bit 2
	uint16_t pmod;        // CMDPMOD du jeu : bits 0-2 = 3 demi-transparent, bit 8 mesh, bit 2 Gouraud
	uint16_t tex;         // face : n° de texture du jeu (après l'animation 0x060FE0E4) ; effet : place dans lv_fx
	uint16_t cle;         // clé du tri (Z, 0..3071)
	uint8_t genre;        // LV_FACE, LV_SPRITE, LV_FX
	uint8_t groupe;       // identifiant de polygone DS d'une commande demi-transparente (rendu.c)
	uint32_t objet;       // objet du jeu (face, sprite)
} LvCmd;

extern LvCmd lv_cmd[LV_MAX];        // maître de 0 à LV_MAITRE_MAX - 1, esclave ensuite
extern uint16_t lv_ordre[LV_MAX];        // commandes dans l'ordre du VDP1 (lv_trier)
extern int lv_nb;                   // commandes rangées dans lv_ordre
extern uint32_t lv_image;                // listes faites (une par image de logique)

void lv_debut(void);                // début de 0x06018E1C : caméra de l'image, listes vides
void lv_esclave(void);              // 0x06018EF6 : 2e maillage des objets puis des entités du décor
bool lv_objet(uint32_t o, bool decor);   // 0x06013E7A / 0x06017518 puis 0x06019020 (maître) ; vrai = rejeté (T = 1)
uint32_t lv_decor(void);           // entités du décor (maître) ; rend l'entité de fin (0 : RAM illisible)
void lv_curseurs_ecrire(void);      // curseurs du jeu 0x060FE170 (commandes) et 0x060FE1D4 (clés) d'après la liste maître
void lv_sprite(uint32_t o, uint32_t cmd, uint32_t cle);   // commande 0x1001 écrite par 0x0601936E en cmd, clé en cle : ajoutée à la liste maître
void lv_effets(void);               // 0x060194B4 : file des effets ajoutée à la liste maître, puis vidée
void lv_trier(void);                // 0x0600DDDC : clé décroissante, maître puis esclave à clé égale
void lv_decor_seul(void);           // viewer : liste des seules entités du décor (sans objets ni effets), triée
// Centre de l'objet o dans l'écran (projection du jeu, sans écrire les tampons) : vrai si gardé.
bool lv_objet_a_lecran(uint32_t o);

#endif
