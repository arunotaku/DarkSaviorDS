// Acteurs : objets posés ou mobiles d'une salle (caisses, portes, paquet de cigarettes, zones de passage...).
// L'état est copié depuis le fichier de la salle pour pouvoir évoluer pendant le jeu (déplacement, destruction).
#ifndef ACTEURS_H
#define ACTEURS_H

#include "salle.h"

#define ACTEURS_MAX 128

typedef struct {
	u16 type;
	u16 modele;           // MODELE_AUCUN : pas de modèle 3D (personnage en sprites, pas encore géré)
	s32 x, y, z;          // unités du jeu
	u16 drapeaux;
	// bits : l'acteur garde 24 octets (ACTEURS_MAX entrées)
	bool visible : 1;
	bool sprite : 1;      // dessiné en sprite par le jeu (objet +9 bit 0x08)
	bool dessus_type : 1; // modèle de son enregistrement posé contre le décor (DsvModele.dessus) ; repris si l'objet a pris un autre
	                      // modèle (interrupteur enfoncé de 015_05 : type 212 -> 213)
	u32 objet;            // adresse de l'objet en RAM Saturn, 0 pour la copie du fichier de la salle
} Acteur;

typedef struct {
	int nb;
	Acteur liste[ACTEURS_MAX];
} Acteurs;

// Objets du jeu en RAM Saturn (créés par 0x06017F88 à l'entrée en salle, mis à jour par les scripts) : à appeler à
// chaque image. Les modèles viennent du fichier de la salle (table par type).
void acteurs_depuis_ram(Acteurs *a, const Salle *s);
// Test de projection des sprites du jeu, 0x06014388 (boucle 0x06018E1C) : faux si hors écran ou profondeur hors 1..3071.
// Matrice et caméra de la dernière image de logique ; registres du jeu et case 0x060DE700 rendus intacts.
bool acteurs_sprite_a_lecran(u32 objet);
// Diagnostic : idem, et copie x, y, profondeur calculés (0x060DE700, +2, +4 ; -32768 en +4 si sauté) dans proj.
bool acteurs_sprite_projection(u32 objet, s16 proj[3]);

#endif
