#include <string.h>
#include "acteurs.h"
#include "saturn_rt.h"
#include "saturn_fdecl.h"

// Objets de 0x100 octets. 0x060DEF00 = Garian (dessiné à part), 0x060DF000 = objet 1, 0x060DF100 = compagnon, puis un
// objet par enregistrement d'acteur de la salle (0x06017F88). La zone suivante (0x060E4F00) est le décor.
#define OBJET_PREMIER 0x060DF000u
#define OBJET_FIN     0x060E4F00u

// Modèle exporté pour un type : la construction (salle_ram.c) donne le même modèle à tous les acteurs d'un type.
static u16 modele_du_type(const Salle *s, u16 type) {
	for (int i = 0; i < s->et->nb_acteurs; i++)
		if (s->acteurs[i].type == type && s->acteurs[i].modele != MODELE_AUCUN)   // type 0 : PNJ sans modèle et brique (066_00)
			return s->acteurs[i].modele;
	return MODELE_AUCUN;
}

// Faces d'un type en RAM Saturn, comme les recopie 0x060180DC dans l'objet +0x1C : table des types (0x060FE1E0) + 2 x mot +4.
#define TABLE_TYPES 0x060FE1E0u
static u32 faces_du_type(u32 c, u16 type) {
	return c + 2 * (rd16s(c + 16 * type + 4) & 0xFFFF);
}

// Modèle dessiné : celui dont l'objet pointe les faces en +0x1C (0x06019020 les lit à chaque image), pas forcément celui de
// son type. L'écran géant de 056 (objet de type 192) prend les faces des types 193-198 des objets de réserve
// (docs/animation_textures.md, dumps ECRAN_GEANT_1/2). Faces d'aucun type de la salle : modèle du type, comme avant.
static u16 modele_de_l_objet(const Salle *s, u32 o, u16 type) {
	u32 c = rd32(TABLE_TYPES), f = rd32(o + 0x1C);
	if (f != faces_du_type(c, type))
		for (int i = 0; i < s->et->nb_acteurs; i++)
			if (s->acteurs[i].modele != MODELE_AUCUN && faces_du_type(c, s->acteurs[i].type) == f)
				return s->acteurs[i].modele;
	return modele_du_type(s, type);
}

bool acteurs_sprite_a_lecran(u32 objet) {
	return acteurs_sprite_projection(objet, NULL);
}

bool acteurs_sprite_projection(u32 objet, s16 proj[3]) {
	uint32_t r[16], t = T, gbr = GBR, macl = MACL, mach = MACH;
	u32 c0 = rd32(0x060DE700u), c4 = rd16s(0x060DE704u);   // 0x06014388 écrit x, y (+0, +2) et profondeur (+4)
	memcpy(r, R, sizeof(r));
	R[9] = objet;
	CALL(A(0x06014388u));   // par la table des routines (comme routines_ds.c) : saturn_fdecl.h ne déclare pas toujours f_06014388
	bool oui = !T;   // T = 1 : objet sauté (0x06018E8C)
	if (proj)
		for (int k = 0; k < 3; k++)
			proj[k] = (s16)rd16s(0x060DE700u + 2 * k);
	memcpy(R, r, sizeof(r));
	T = t; GBR = gbr; MACL = macl; MACH = mach;
	wr32(0x060DE700u, c0);
	wr16(0x060DE704u, c4);
	return oui;
}

// Mêmes règles que la boucle d'affichage du jeu, 0x06018E1C (PROGRAM.002) :
//   +8 (long) négatif : fin de liste ; +0xA bit 0x80 ou +9 bit 0x01 : non dessiné ;
//   +9 bit 0x08 : sprite, sauté si 0x06014388 le voit hors écran ou trop loin, puis 0x0601936E ; sinon modèle (0x06019020, faces pointées par +0x1C).
void acteurs_depuis_ram(Acteurs *a, const Salle *s) {
	a->nb = 0;
	for (u32 o = OBJET_PREMIER; o < OBJET_FIN && a->nb < ACTEURS_MAX; o += 0x100) {
		if (rd32(o + 8) & 0x80000000u)
			break;
		u32 b9 = rd8(o + 9);
		if ((rd8(o + 0xA) & 0x80) || (b9 & 0x01))
			continue;
		Acteur *e = &a->liste[a->nb++];
		e->type = rd16s(o + 6) & 0xFFFF;
		e->sprite = (b9 & 0x08) != 0;
		e->objet = o;
		e->modele = e->sprite ? MODELE_AUCUN : modele_de_l_objet(s, o, e->type);
		// modèle de l'enregistrement de l'objet (objet 0x060DF200 + 0x100 j = enregistrement j) posé contre le décor : repris si le
		// jeu a changé le type de l'objet (interrupteur de 015_05 enfoncé : type 212 -> 213, dump A18ENFONCE)
		e->dessus_type = false;
		{
			const int j = (int)((o - OBJET_PREMIER) >> 8) - 2;
			const u16 dm = j >= 0 && j < s->et->nb_acteurs ? s->acteurs[j].modele : MODELE_AUCUN;
			e->dessus_type = !e->sprite && dm != MODELE_AUCUN && dm != e->modele && dm < s->et->nb_modeles && s->modeles[dm].dessus;
		}
		// x et z échangés comme les quads (même convention que saturn_lire dans main.c)
		e->z = (s16)rd16s(o + 0);
		e->y = (s16)rd16s(o + 2);
		e->x = (s16)rd16s(o + 4);
		// enregistrement +8 bits 0x7000 -> objet +8 << 9 (0x060180DC) : le bit 0x4000 du fichier est +9 bit 0x80
		e->drapeaux = (b9 & 0xE0) << 7;
		// le bit 0x80 de +9 (zone de passage dans le fichier) n'est pas testé par la boucle d'affichage du jeu :
		// l'objet est dessiné (marqué « P » dans le diagnostic)
		e->visible = !e->sprite || acteurs_sprite_a_lecran(o);
	}
}
