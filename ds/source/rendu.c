// Rendu 3D de l'écran du haut : la liste VDP1 de l'image (liste_vdp1.c, mêmes commandes et même ordre que le VDP1 de la Saturn),
// dessinée commande par commande dans l'ordre du tri, comme le VDP1 la peint.
//
// Repère : points de l'écran Saturn (352 x 240, origine au centre, y vers le bas), déjà projetés par le jeu ; la DS les reçoit tels
// quels dans une projection orthographique (x / 176, -y / 120 : l'écran Saturn étiré sur 256 x 192, même image qu'en 4:3). Texture
// affine comme le VDP1 (pas de correction de perspective). Profondeur = rang dans la liste : la commande n est plus proche que
// toutes celles d'avant (RANG_Z - RANG_PAS x n), ce qui donne l'ordre du peintre du VDP1 avec le tampon de profondeur de la DS :
// opaques et semi-transparents (que la DS dessine après les opaques) se recouvrent comme sur Saturn.
#include <stdlib.h>
#include <string.h>

#include "rendu.h"
#include "liste_vdp1.h"
#include "saturn_rt.h"
#include "palettes.h"
#include "perf.h"
#include "systemes.h"
#include "feux.h"        // FEUX_BLOC : bloc de carrés des feux d'artifice non écrit (feux.c)

#define CAM_FOCALE  0x060DE010u
#define OBJET_JOUEUR 0x060DEF00u

extern FxEntree lv_fx[LV_FX_MAX];   // liste_vdp1.c

// Profondeurs (z de la vue, 4.12, w = 1) : rang n de la liste à RANG_Z - RANG_PAS n (1 022 commandes au plus, plus 16 du module 497) ;
// un pas du z vaut 4 unités du tampon de profondeur ((z << 14) / w), deux rangs ne se confondent jamais. Module de fond 445 : derrière
// tout (FOND_Z).
#define RANG_Z   4000
#define RANG_PAS 3
#define FOND_Z   4090

// Gouraud du VDP1 (0x06019254) : chaque composante de la couleur du coin est ajoutée (g - 16) aux texels. La DS multiplie la texture
// par la couleur du sommet : g / 16 (calage GOURAUD_REF), ou, si un coin éclaircit (g > 16), mode « highlight » (GBATEK « Toon /
// Highlight ») : texture x sommet + table[rouge du sommet]. Sommet (i, 31, 31), i de 23 à 30 pour k = g - 16 de 15 à 1 : table[i] =
// 2 (31 - i) sur chaque composante, plus ce que perd le rouge multiplié par (i + 1) / 32 pour une composante de 18.
// Calage (la DS multiplie, le VDP1 ajoute g - 16) : égal à la Saturn pour une composante de texture de GOURAUD_REF ; 16 donnait
// une image plus sombre que la Saturn (titre de 076_01) : les texels clairs perdaient plus que (16 - g) [jugé Aru].
#define GOURAUD_REF 24
static u8 g_mod[32];   // composante g du jeu -> composante de la couleur du sommet (modulation)
static u8 g_ecl[32];   // composante g > 16 -> rouge du sommet en mode highlight

static void gouraud_preparer(void) {
	for (int g = 0; g < 32; g++) {
		int v = g >= 16 ? 31 : (32 * (GOURAUD_REF - 16 + g) + GOURAUD_REF / 2) / GOURAUD_REF - 1;
		g_mod[g] = (u8)(v < 0 ? 0 : v);
		g_ecl[g] = (u8)(g <= 16 ? 31 : 31 - ((g - 16 + 1) >> 1));
	}
	u16 toon[32];
	for (int i = 0; i < 32; i++) {
		const int a = 2 * (31 - i), r = a + (18 * (31 - i) + 16) / 32;
		toon[i] = i >= 23 ? RGB15(r > 31 ? 31 : r, a, a) : 0;
	}
	glSetToonTable(toon);
	glEnable(GL_TOON_HIGHLIGHT);
}

void rendu_init(void) {
	glInit();
	glEnable(GL_TEXTURE_2D);
	glEnable(GL_ANTIALIAS);
	glEnable(GL_BLEND);
	glClearColor(0, 0, 0, 31);   // écran arrière noir, comme sur Saturn dans les salles
	glClearPolyID(63);
	glClearDepth(0x7FFF);
	glViewport(0, 0, 255, 191);

	vramSetBankA(VRAM_A_TEXTURE);
	vramSetBankB(VRAM_B_TEXTURE);
	vramSetBankF(VRAM_F_TEX_PALETTE);
	gouraud_preparer();
	salle_zone_reserver();   // zone décor fixe, avant toute autre texture (salle.c)
}

void rendu_fond_transparent(bool oui) {
	glClearColor(0, 0, 0, oui ? 0 : 31);
}

// Sans RBG0 : écran arrière du VDP2 (BKTA, décalage de couleur compris) = couleur d'effacement de la 3D, opaque.
void rendu_fond_couleur(u16 c) {
	glClearColor(c & 31, (c >> 5) & 31, (c >> 10) & 31, 31);
}

// Textures de la salle par n° du jeu (0..511) : place dans la zone décor (salle_texture_lier), taille en texels ; -1 : absente.
static s16 tex_place[512];
static u16 tex_l[512], tex_h[512];

void rendu_salle(const Salle *s) {
	rendu_vdp1_nb = 0;   // les commandes VDP1 du module de fond de la salle quittée ne sont plus en RAM
	memset(tex_place, 0xFF, sizeof tex_place);
	if (!s->numeros)
		return;
	for (int j = 0; j < s->nb_ids; j++) {
		const u32 n = s->numeros[j] & 511;
		tex_place[n] = (s16)s->ids[j];
		tex_l[n] = s->textures[j].largeur;
		tex_h[n] = s->textures[j].hauteur;
	}
}

s32 rendu_focale_image;   // rendu.h
void rendu_liste_objets_debut(void) {
	rendu_focale_image = (s16)rd16s(CAM_FOCALE);
}

bool rendu_objet_a_lecran(u32 o) {
	return lv_objet_a_lecran(o);
}

// ---- Commandes ---------------------------------------------------------------------------------------------------------------
// Sommets envoyés en demi-points de l'écran Saturn (2 x, 2 y ; projection de rendu_image en conséquence). Le VDP1 peint un polygone
// bords compris : de x = 0 à x = 10, 11 points. La DS ne peint que l'intérieur, et deux faces voisines (dalles du sol, entités du
// décor différentes) laissaient des fentes d'un point où se voyait le fond. Chaque coin est donc poussé d'un point vers l'extérieur
// sur chaque axe où il est au-delà du centre de la face (2 v + 2 à droite ou en bas, 2 v à gauche ou en haut, 2 v + 1 au centre) :
// même couverture que le VDP1 pour un rectangle, un demi-point de plus de chaque côté sinon.
static inline s32 bord(s32 v, s32 somme4) {
	const s32 v4 = 4 * v;
	return 2 * v + (v4 > somme4 ? 2 : v4 < somme4 ? 0 : 1);
}

#define POLY_1POINT (1u << 13)   // polygone d'un point dessiné à toute profondeur (GBATEK POLYGON_ATTR bit 13)

typedef struct {
	u32 fmt;          // POLYGON_ATTR envoyé
	s32 tex;          // n° de texture du jeu liée, -1 : autre (sprite, effet, aucune)
	s16 du;           // texture liée : colonne dans la zone, réduite de moitié
	int demi;
	s32 u1, v1;       // coin opposé de la texture liée (1/16 de texel)
	bool ouvert;      // BEGIN_VTXS envoyé depuis le dernier changement de format ou de texture
} Etat;

static inline void format(Etat *s, u32 fmt) {
	if (fmt != s->fmt) {
		glPolyFmt(fmt);
		s->fmt = fmt;
		s->ouvert = false;
	}
}

static inline void ouvrir(Etat *s) {
	if (!s->ouvert) {
		glBegin(GL_QUADS);
		s->ouvert = true;
	}
}

// Format d'une commande (PMOD du jeu) et couleurs de ses sommets. Demi-transparente (bits 0-2 = 3) et mesh (bit 8, damier du VDP1)
// : alpha 16. Mesh : identifiant commun (une face mesh sur une autre ne change rien sur Saturn, le damier est le même) ; la DS ne pose
// pas un point semi-transparent sur un point semi-transparent de même identifiant. Demi-transparente : identifiant de son objet.
static inline u32 format_de(const LvCmd *c, u16 col[4]) {
	u32 fmt = POLY_CULL_NONE | POLY_1POINT;
	const u32 pm = c->pmod;
	if (pm & 0x100)
		fmt |= POLY_ALPHA(16) | POLY_ID(4);
	else if ((pm & 7) == 3)
		fmt |= POLY_ALPHA(16) | POLY_ID(c->groupe);
	else
		fmt |= POLY_ALPHA(31) | POLY_ID(1);
	if (!(pm & 4)) {
		col[0] = col[1] = col[2] = col[3] = 0x7FFF;
		return fmt;
	}
	u32 hi = 0;
	for (int k = 0; k < 4; k++) {
		const u32 g = c->g[k];
		hi |= ((g & 31) > 16) | (((g >> 5) & 31) > 16) | (((g >> 10) & 31) > 16);
	}
	if (hi) {
		for (int k = 0; k < 4; k++)
			col[k] = RGB15(g_ecl[c->g[k] & 31], 31, 31);
		return fmt | POLY_TOON_HIGHLIGHT;
	}
	for (int k = 0; k < 4; k++) {
		const u32 g = c->g[k];
		col[k] = RGB15(g_mod[g & 31], g_mod[(g >> 5) & 31], g_mod[(g >> 10) & 31]);
	}
	return fmt;
}

// Face (distorted sprite du VDP1, 0x1002) : coins A, B, C, D sur la texture entière, A = (0, 0), B = (l, 0), C = (l, h), D = (0, h).
static void face(Etat *s, const LvCmd *c, s32 z) {
	if (c->tex != s->tex) {
		const s32 k = tex_place[c->tex & 511];
		if (k < 0)
			return;
		salle_texture_lier(k, &s->du, &s->demi);
		s->tex = c->tex;
		s->u1 = (tex_l[c->tex & 511] << 4) >> s->demi;
		s->v1 = (tex_h[c->tex & 511] << 4) >> s->demi;
		s->ouvert = false;
	}
	u16 col[4];
	format(s, format_de(c, col));
	ouvrir(s);
	const s32 du = s->du, u1 = s->u1 + du, v1 = s->v1;
	const s32 sx = c->x[0] + c->x[1] + c->x[2] + c->x[3], sy = c->y[0] + c->y[1] + c->y[2] + c->y[3];
	GFX_COLOR = col[0];
	GFX_TEX_COORD = TEXTURE_PACK(du, 0);
	GFX_VERTEX16 = (u16)bord(c->x[0], sx) | (u32)(u16)bord(c->y[0], sy) << 16;
	GFX_VERTEX16 = (u16)z;
	GFX_COLOR = col[1];
	GFX_TEX_COORD = TEXTURE_PACK(u1, 0);
	GFX_VERTEX_XY = (u16)bord(c->x[1], sx) | (u32)(u16)bord(c->y[1], sy) << 16;
	GFX_COLOR = col[2];
	GFX_TEX_COORD = TEXTURE_PACK(u1, v1);
	GFX_VERTEX_XY = (u16)bord(c->x[2], sx) | (u32)(u16)bord(c->y[2], sy) << 16;
	GFX_COLOR = col[3];
	GFX_TEX_COORD = TEXTURE_PACK(du, v1);
	GFX_VERTEX_XY = (u16)bord(c->x[3], sx) | (u32)(u16)bord(c->y[3], sy) << 16;
#if PERF
	perf_r_quads++;
	perf_r_transp += (s->fmt & POLY_ALPHA(31)) != POLY_ALPHA(31);
#endif
}

// Sprite agrandi à deux coins (0x1001) : A et C, bords compris comme le VDP1 ; image retournée si C est avant A (ou bits de sens
// du CMDCTRL, effets). Texture entière de l'image.
static void rectangle(Etat *s, const LvCmd *c, const SpriteTex *t, u32 sens, s32 z) {
	u16 col[4];
	const u32 fmt = format_de(c, col);
	GFX_TEX_FORMAT = t->fmt;
	GFX_PAL_FORMAT = t->pal;
	glGlob->activeTexture = 0;   // format écrit sans libnds (voir salle_texture_lier)
	s->tex = -1;
	s->ouvert = false;
	format(s, fmt);
	ouvrir(s);
	const s32 xa = c->x[0], ya = c->y[0], xc = c->x[2], yc = c->y[2];
	const s32 x0 = 2 * xa + (xa > xc ? 2 : 0), x1 = 2 * xc + (xc >= xa ? 2 : 0);   // demi-points, bords compris
	const s32 y0 = 2 * ya + (ya > yc ? 2 : 0), y1 = 2 * yc + (yc >= ya ? 2 : 0);
	const s32 w = t->w << 4, h = t->h << 4;
	const s32 u0 = (sens & 0x10 ? w : 0) + t->du, u1 = (sens & 0x10 ? 0 : w) + t->du;
	const s32 v0 = sens & 0x20 ? h : 0, v1 = sens & 0x20 ? 0 : h;
	GFX_COLOR = col[0];
	GFX_TEX_COORD = TEXTURE_PACK(u0, v0);
	GFX_VERTEX16 = (u16)x0 | (u32)(u16)y0 << 16;
	GFX_VERTEX16 = (u16)z;
	GFX_COLOR = col[1];
	GFX_TEX_COORD = TEXTURE_PACK(u1, v0);
	GFX_VERTEX_XY = (u16)x1 | (u32)(u16)y0 << 16;
	GFX_COLOR = col[2];
	GFX_TEX_COORD = TEXTURE_PACK(u1, v1);
	GFX_VERTEX_XY = (u16)x1 | (u32)(u16)y1 << 16;
	GFX_COLOR = col[3];
	GFX_TEX_COORD = TEXTURE_PACK(u0, v1);
	GFX_VERTEX_XY = (u16)x0 | (u32)(u16)y1 << 16;
}

// Sprite d'un objet (0x0601936E) : image de sa case. Garian avec garian.dss (PROGRAM.108) : image de sa case fixe ; avec le fichier d'un
// autre objet (main.c GARIAN_FICHIER) : case prise comme celle d'un PNJ, et tant que sa 1re image n'est pas copiée, l'image de
// garian.dss encore dans sa case (au passage de PROGRAM.108 à PROGRAM.190, Garian qui se prosterne, J.Port 011_01_p1, dump
// GARIANIMPLORE : Garian disparaissait une image de logique, pas sur Saturn).
static void sprite(Etat *s, const LvCmd *c, const Personnage *p, s32 z) {
	SpriteTex t;
	bool ok;
	if (c->objet == OBJET_JOUEUR && p && !p->objet_ram)
		ok = sprites_tex(p->sprites, p->image, &t);
	else {
		ok = sprites_ram_tex(c->objet, &t);
		if (!ok && c->objet == OBJET_JOUEUR && p && p->repli_dss && sprites_ram_pas_servie(OBJET_JOUEUR))
			ok = sprites_tex(p->sprites, p->sprites->courante, &t);
	}
	if (ok)
		rectangle(s, c, &t, 0, z);
}

// Effet (file 0x060E8F00, 0x060194B4) : CMDCTRL 0x1001 | sens (+0xC bits 4-5), PMOD +0x10 ; image de la zone des effets.
static void effet(Etat *s, const LvCmd *c, Sprites *perso, s32 z) {
	const FxEntree *x = &lv_fx[c->tex];
	SpriteTex t;
	if (!sprites_fx_tex(x, perso, &t))
		return;
	LvCmd r = *c;
	r.x[0] = x->xa; r.y[0] = x->ya; r.x[2] = x->xc; r.y[2] = x->yc;
	r.pmod = x->pm & ~4u;   // Gouraud des effets : non écrit par 0x060194B4 (sans effet ici)
	r.groupe = 6;
	rectangle(s, &r, &t, x->sens, z);
}

// ---- Modules -------------------------------------------------------------------------------------------------------------------
// Commandes VDP1 d'un module de fond (PROGRAM.445 : feux d'artifice de 011_06 et 056_07). Sur Saturn, 0x0600DA08 fait sauter la
// première commande de la liste du jeu vers la VRAM VDP1 0x70000, où le module recopie son tampon à chaque image (*0x26000C,
// 0x261E94), terminé par un saut vers la suite de la liste : ces polygones sont dessinés avant tout le reste. Sur DS la copie
// note seulement où est le tampon en RAM Saturn (service_feux.h, 0x261F74) et il est dessiné d'ici : polygones de couleur unie
// (+0 = 4, +6 couleur, +0xC quatre coins en points de l'écran Saturn), jusqu'à la commande de saut. Rectangle englobant, bords
// compris comme le VDP1 (carrés de 3 x 3 points), derrière toute la liste (FOND_Z).
// Le demi-transparent du VDP1 (PMOD 0x8EB) ne mélange qu'avec un point déjà dessiné par le VDP1 : opaque ici.
u32 rendu_vdp1_src, rendu_vdp1_nb;

typedef struct {
	u32 derniere;   // dernière couleur du jeu décalée
	u16 jeu[16], ds[16];
	u32 couleur_envoyee;
	bool z_pose;
} Chaine;

static inline __attribute__((always_inline)) void chaine_carre(Chaine *s, s32 x0, s32 x1, s32 y0, s32 y1, u32 c) {
	if (x1 < -176 || x0 >= 176 || y1 < -120 || y0 >= 120)   // hors de l'écran Saturn (352 x 240)
		return;
	if (c != s->derniere) {   // décalage de couleur de l'écran des sprites (lueur du bouquet : COAR/G/B)
		s->derniere = c;
		for (int i = 0; i < 16; i++)
			s->jeu[i] = c;
		palettes_decaler(s->jeu, s->ds);
	}
	if (c != s->couleur_envoyee) {
		s->couleur_envoyee = c;
		GFX_COLOR = s->ds[1] & 0x7FFF;
	}
	const u32 g = (u16)(2 * x0), d = (u16)(2 * x1 + 2), h = (u32)(u16)(2 * y0) << 16, b = (u32)(u16)(2 * y1 + 2) << 16;   // demi-points
	if (s->z_pose)
		GFX_VERTEX_XY = g | h;   // z du dernier sommet (FOND_Z)
	else {
		GFX_VERTEX16 = g | h;
		GFX_VERTEX16 = FOND_Z;
		s->z_pose = true;
	}
	GFX_VERTEX_XY = d | h;
	GFX_VERTEX_XY = d | b;
	GFX_VERTEX_XY = g | b;
}

// Rectangle d'un carré de 0x26183C depuis son point projeté (x, y) : coins x - 1, x + 1, y - 1, y + 1 écrits en mots de 16 bits
// (repli compris), comme les lirait la boucle des commandes [vérifié hors DS : recherche_perf/feux/verifier_x3.c].
static inline __attribute__((always_inline)) void chaine_point(s32 x, s32 y, s32 *x0, s32 *x1, s32 *y0, s32 *y1) {
	const s32 a = (s16)(x - 1), b = (s16)(x + 1), h = (s16)(y - 1), l = (s16)(y + 1);
	*x0 = a < b ? a : b;
	*x1 = a < b ? b : a;
	*y0 = h < l ? h : l;
	*y1 = h < l ? l : h;
}

static void dessiner_chaine_vdp1(void) {
	const u32 nb = rendu_vdp1_nb;
	const ram8 *p = nb ? saturn_bloc(rendu_vdp1_src, nb * 32) : NULL;
	if (!p)
		return;
	Chaine s;
	s.derniere = 0xFFFFFFFF;
	s.couleur_envoyee = 0xFFFFFFFF;
	s.z_pose = false;
	glPolyFmt(POLY_ALPHA(31) | POLY_ID(5) | POLY_CULL_NONE | POLY_1POINT);
	GFX_TEX_FORMAT = 0;
	glGlob->activeTexture = 0;   // format écrit sans libnds (voir salle_texture_lier)
	glBegin(GL_QUADS);
	for (u32 k = 0; k < nb; k++, p += 32) {
		const u32 ctrl = RAM_L16(p);
		if (ctrl & 0xB000)   // fin de liste ou saut : retour à la liste du jeu
			break;
		if ((ctrl & 0x4000) || (ctrl & 0xF) != 4)   // commande sautée, ou autre qu'un polygone
			continue;
		const u32 c = RAM_L16(p + 6) & 0x7FFF;
		s32 x0 = 32767, x1 = -32768, y0 = 32767, y1 = -32768;
		if (RAM_L16(p + 2) == FEUX_BLOC) {   // bloc de 256 carrés non écrit (feux.c feux_polygones) : depuis les points
			const u32 n = nb - k < 256 ? nb - k : 256;   // commandes du bloc avant la fin de la liste
			const ram8 *q = saturn_bloc(RAM_L32(p + 12), 256 * 6);
			for (u32 i = 0; q && i < n; i++, q += 6) {
				chaine_point((s16)RAM_L16(q), (s16)RAM_L16(q + 2), &x0, &x1, &y0, &y1);
				chaine_carre(&s, x0, x1, y0, y1, c);
			}
			k += n - 1;
			p += 32 * (n - 1);
			continue;
		}
		for (int i = 0; i < 4; i++) {
			const s32 x = (s16)RAM_L16(p + 12 + 4 * i), y = (s16)RAM_L16(p + 14 + 4 * i);
			if (x < x0) x0 = x;
			if (x > x1) x1 = x;
			if (y < y0) y0 = y;
			if (y > y1) y1 = y;
		}
		chaine_carre(&s, x0, x1, y0, y1, c);
	}
	glColor3b(255, 255, 255);
}

// Sprites VDP1 d'un module (PROGRAM.497 : roses bleues sur Garian, dump ROSECOMBATGRACON). Sur Saturn, 0x29237A (depuis la liste
// VDP1 du jeu 0x0600DA08) appelle *0x2FBA08 = 0x261400, qui recopie 16 commandes de son tampon à la place courante de la liste puis
// la termine : elles sont dessinées après tout le reste, dans l'ordre, tant que *0x2FBA08 > 0 (remis à 0 par le tick 0x2922CC). Sur
// DS (service 0x261400 de saturn_rt.c) : adresse et nombre notés dans rendu_vdp1_src / rendu_vdp1_nb (ceux de 445 : les deux modules
// partagent la zone 0x260000, jamais chargés ensemble), dessinés d'ici comme les effets (image et palettes du slot du module), aux
// rangs qui suivent la liste.
static void dessiner_sprites_vdp1(Etat *s, int rang) {
	u32 nb = 0;
	if (!rendu_vdp1_nb || (int32_t)rd32(0x002FBA08u) <= 0)
		return;
	while (nb < rendu_vdp1_nb && nb < 16 && !(rd16s(rendu_vdp1_src + 32 * nb) & 0xB000))   // jusqu'à une fin de liste ou un saut
		nb++;
	for (u32 k = 0; k < nb; k++) {
		const u32 q = rendu_vdp1_src + 32 * k;
		FxEntree x;
		SpriteTex t;
		if ((rd16s(q) & 0x4000) || !sprites_vdp1_lire(q, 0, &x) || !sprites_fx_tex(&x, NULL, &t))   // sautée, autre, image absente
			continue;
		LvCmd c;
		c.x[0] = x.xa; c.y[0] = x.ya; c.x[2] = x.xc; c.y[2] = x.yc;
		c.pmod = x.pm & ~4u;
		c.groupe = 6;
		rectangle(s, &c, &t, x.sens, RANG_Z - RANG_PAS * (rang + (int)k));
	}
}

// ---- Image ---------------------------------------------------------------------------------------------------------------------
int rendu_image(const Salle *s, const Acteurs *a, const Camera *c, const OptionsRendu *o) {
	(void)s; (void)a; (void)c;
	// Projection orthographique : x / 352, -y / 240 (sommets en demi-points ; écran Saturn étiré sur 256 x 192), z tel quel, w = 1
	// (4.12 ; colonnes de la matrice dans l'ordre de MATRIX_LOAD4x4, une ligne par entrée x, y, z, 1).
	glMatrixMode(GL_PROJECTION);
	MATRIX_LOAD4x4 = 4096 * 4096 / 352; MATRIX_LOAD4x4 = 0; MATRIX_LOAD4x4 = 0; MATRIX_LOAD4x4 = 0;
	MATRIX_LOAD4x4 = 0; MATRIX_LOAD4x4 = -4096 * 4096 / 240; MATRIX_LOAD4x4 = 0; MATRIX_LOAD4x4 = 0;
	MATRIX_LOAD4x4 = 0; MATRIX_LOAD4x4 = 0; MATRIX_LOAD4x4 = 4096; MATRIX_LOAD4x4 = 0;
	MATRIX_LOAD4x4 = 0; MATRIX_LOAD4x4 = 0; MATRIX_LOAD4x4 = 0; MATRIX_LOAD4x4 = 4096;
	glMatrixMode(GL_MODELVIEW);
	glLoadIdentity();
	glColor3b(255, 255, 255);
	sprites_ram_image();

#if PERF
	u32 t0 = cpuGetTiming(), t_spr = 0, t_fx = 0;
#endif
	dessiner_chaine_vdp1();

	const Personnage *p = o->personnage;
	Etat e = { .fmt = 0xFFFFFFFF, .tex = -1, .ouvert = false };
	for (int i = 0; i < lv_nb; i++) {
		const LvCmd *k = &lv_cmd[lv_ordre[i]];
		const s32 z = RANG_Z - RANG_PAS * i;
#if PERF
		// F0 (perf.h perf_r_gx) : FIFO 3D pleine (GXSTAT bit 24) = l'écriture suivante bloquerait le processeur ; on attend qu'elle
		// redescende sous la moitié (bit 25) et on compte ce temps. Même travail du moteur ; le processeur attendait déjà, ici il le dit.
		if (GFX_STATUS & (1u << 24)) {
			const uint32_t t = cpuGetTiming();
			while (!(GFX_STATUS & (1u << 25)))
				;
			perf_r_gx += cpuGetTiming() - t;
		}
#endif
		if (k->genre == LV_FACE)
			face(&e, k, z);
		else if (k->genre == LV_SPRITE) {
#if PERF
			const u32 t = cpuGetTiming();
#endif
			sprite(&e, k, p, z);
#if PERF
			t_spr += cpuGetTiming() - t;
#endif
		} else if (o->fx) {
#if PERF
			const u32 t = cpuGetTiming();
#endif
			effet(&e, k, p ? p->sprites : NULL, z);
#if PERF
			t_fx += cpuGetTiming() - t;
#endif
		}
	}
#if PERF
	u32 t_fin = cpuGetTiming();
	perf_r[R_ACTEURS] = t_spr;
	perf_r[R_FX] = t_fx;
	perf_r[R_DECOR] = t_fin - t0 - t_spr - t_fx;
#endif
	dessiner_sprites_vdp1(&e, lv_nb);
	glColor3b(255, 255, 255);

#if PERF
	perf_r[R_FIN] = cpuGetTiming() - t_fin;
	{   // F0 : temps que le moteur géométrique met à finir ce qui reste dans sa FIFO (bit 27 de GXSTAT : occupé)
		const uint32_t t = cpuGetTiming();
		while (GFX_STATUS & (1u << 27))
			;
		perf_r_gx_fin = cpuGetTiming() - t;
	}
#endif
	return GFX_POLYGON_RAM_USAGE;   // à lire avant glFlush (remis à 0 à l'échange), fait par main.c (rendu_echanger)
}
