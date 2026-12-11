#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "salle.h"
#include "systemes.h"
#include "salle_ram.h"
#include "salle_fichier.h"
#include "saturn_rt.h"
#include "modules.h"
#include "palettes.h"
#ifdef ZONE_HORS_DS   // le vérificateur fait les plans des groupes (salles.pak) ; la DS les lit
#include "reglages_reductions.h"
#include "liens_salles.h"   // liens sans fondu, portes et scripts (outils/extraction/liens_salles.py)
#endif
#include "perf.h"

static void vides_oublier(void);   // place libre des changements de salle (salle_zone_cases_vider)

// Dernier échec de salle_construire, affiché par main.c : SALLE_OK, ABSENT (fichier de la carte), MEMOIRE (tampon trop petit
// pour salle_taille octets), FORMAT (coordonnées hors limites).
int salle_echec;
long salle_taille;

// Un seul tampon de salle, réutilisé à chaque salle : réserver puis libérer une salle à chaque changement morcelait le tas.
// Il reçoit les salles construites (salle_ram.c, 159 Ko au plus : 024_11), leurs noms GL et la liste des textures à envoyer.
// Pas les pixels : lus dans le fichier de la carte texture par texture, juste avant l'envoi (passage, docs/chargeur_de_salle.md « Tampon de salle »).
#define TAMPON_SALLE SALLE_TAMPON_TAILLE
// Tableau fixe (et non malloc) : adresse connue de l'éditeur de liens, où ds/modules.sh place le titre PROGRAM.506 (modules.c).
u8 salle_tampon[SALLE_TAMPON_TAILLE] __attribute__((aligned(32)));
static u8 *const tampon = salle_tampon;

// Zone décor fixe (fil « Zones fixes VRAM décor et sprites »), comme la zone des textures du VDP1
// (0x25C08000-0x25C47800) : réservée une fois au démarrage (salle_zone_reserver), jamais rendue à libnds, donc jamais morcelée
// par les sprites. Les textures du groupe de salles y sont rangées dans une bande de 256 pixels de large (4 bits par pixel :
// 128 octets par ligne), chacune dans un rectangle : l'image, plus à gauche, à droite et en bas ses colonnes et lignes du bord
// recopiées, autant que les uv des faces dépassent de l'image, plus 1 à droite et en bas (u = largeur lit la colonne
// suivante, et u = largeur + 2 au bord d'un quad élargi lit la colonne largeur + 2). En haut, rien : la DS bloque t sous 0
// sur la 1re ligne de la texture, qui est celle de l'image.
// Rangement : MaxRects (meilleur côté court, plus bas d'abord), comme outils/verifier_salles (même code).
#define ZONE_LIGNE 128               // octets d'une ligne de 256 pixels
static u32 zone_debut;               // octet de la zone dans la VRAM des textures (mode LCD : VRAM_A + octet, banques A puis B)
static int zone_lignes;              // lignes réservées et contiguës (décor, cases, puis effets)
static int cases_lignes;             // fin du décor et des cases (1600) ; zone des effets ensuite, jusqu'à zone_lignes
// Décor : les 1312 premières lignes (plus haute salle seule 1202 lignes, 048_10, verifier_salles). Le reste de la zone
// ne reçoit que les cases des sprites (salle_zone_case) : décor + cases d'une salle 1432 lignes au plus (011_06),
// plus la case fixe de Garian en bas à gauche (salle_zone_fixe, 89 x 91 : lignes
// 1509-1599). Décor et cases : 1600 lignes (200 Ko) ; les 448 lignes suivantes (56 Ko, fin des banques A et B) sont la zone
// des effets (salle_zone_effet, fin du fichier).
#ifndef DECOR_LIGNES   // le vérificateur hors DS (outils/verifier_salles) la donne plus haute
#define DECOR_LIGNES 1312
#endif
static int decor_lignes;             // min(cases_lignes, DECOR_LIGNES)

// Textures dans la zone, gardées d'une salle à l'autre de la même carte. Le jeu ne recharge ses textures (0x06017DB0) que si la
// carte change : entrée de salle 0x0600DAFA, test de l'octet +0 de 0x06020348 contre la carte en RAM 0x060FDC51 (0x0600DB84 :
// même carte -> saut en 0x0600DC6E, décor et acteurs seulement). Le n° de texture du jeu (table DSV_NUMEROS_TEXTURES) désigne la
// même image et la même palette dans toutes les salles d'une carte : une texture déjà dans la zone n'est ni relue ni recopiée,
// tant que sa place convient au nouveau groupe. Sinon la zone est vidée et le groupe entier y est rangé de nouveau.
typedef struct {
	u16 numero;                      // n° de texture du jeu
	u8 pal;                          // palette du jeu (0..255)
	u8 demi;                         // réduite de moitié (reductions)
	u8 bg, bd, bb;                   // bords recopiés à gauche, à droite, en bas (pixels de la texture rangée)
	u8 presente;                     // pixels copiés dans la zone
	u16 x, y, rw, rh;                // rectangle dans la zone (pixel, ligne, largeur, hauteur), bords compris
	u32 fmt;                         // GFX_TEX_FORMAT : origine à la ligne y, largeur 256, hauteur puissance de 2 >= rh
	s16 du;                          // ajouté aux u (1/16 de texel) : colonne de l'image dans la bande
} Place;
static Place cache[NB_TEXTURES_MAX];
static int nb_cache;
static int cache_carte = -1;

// Palettes du décor partagées, comme la Saturn : le VDP1 a 256 palettes de 16 couleurs en VRAM 0x05C77000 (table B copiée par
// 0x0600D7A2), et chaque face désigne la sienne par son n°. Sur DS, une seule palette en VRAM par palette du jeu, portée par un
// nom GL sans image (glColorTableEXT de libnds la range en banque F) : pal_nom[p] (-1 : pas en VRAM), pal_fmt[p] son adresse
// pour GFX_PAL_FORMAT, écrite au dessin (salle_texture_lier). Supprimée quand plus aucune texture du groupe ne l'utilise.
// pal_base[p] : couleurs d'envoi de la palette p, en u16 depuis le début du tampon (salle_ram.c, couleurs de la table B de SA carte),
// pour refaire la palette (palettes.c) même quand le jeu a déjà chargé la carte suivante (fondu au noir d'un changement de carte : la
// table B 0x060FE1E4 désigne alors les palettes de la nouvelle carte). Remise à jour quand le tampon est reconstruit (construire).
static int pal_nom[SALLE_PALETTES] = { [0 ... SALLE_PALETTES - 1] = -1 };
static u32 pal_fmt[SALLE_PALETTES];
static u32 pal_base[SALLE_PALETTES];

#ifdef ZONE_HORS_DS
// Textures réduites de moitié pour que les plus grosses salles tiennent dans la zone : choix d'Aru dans reglages/reductions.xml,
// par fichier de carte, et pour une salle qui a sa propre ligne (elle y remplace celle de la carte : écran géant de 056_07).
// Réduites à la construction (outils/extraction/reglages_reductions.py) : pixels dans nitro:/reductions.bin, position de chacune
// dans REDUCTIONS (reglages_reductions.h, trié par fichier, salle (0xFFFF : toute la carte, REDUCTION_TOUTE dans la table) puis n°).
// -1 : taille réelle.
static long reduction_chercher(int fichier, int salle, int numero) {
	int a = 0, b = REDUCTIONS_NB - 1;
	while (a <= b) {
		const Reduction *r = &REDUCTIONS[(a + b) / 2];
		int rs = r->salle == REDUCTION_TOUTE ? 0xFFFF : r->salle;   // ligne de toute la carte : même place dans le tri
		int d = r->fichier != fichier ? r->fichier - fichier : rs != salle ? rs - salle : r->numero - numero;
		if (d == 0)
			return (long)r->off;
		if (d < 0)
			a = (a + b) / 2 + 1;
		else
			b = (a + b) / 2 - 1;
	}
	return -1;
}

// Ligne qui vaut pour la salle (n° dans la carte) : la sienne si elle en a une, sinon celle de la carte.
static int reduction_ligne(int fichier, int salle) {
	for (int i = 0; i < REDUCTIONS_SALLES_NB; i++)
		if (REDUCTIONS_SALLES[i].fichier == fichier && REDUCTIONS_SALLES[i].salle == salle)
			return salle;
	return 0xFFFF;
}

// Pixels réduits d'une texture : les mêmes quelle que soit la ligne qui la réduit.
static long reduction_pixels(int fichier, int numero) {
	long off = reduction_chercher(fichier, 0xFFFF, numero);
	for (int i = 0; off < 0 && i < REDUCTIONS_SALLES_NB; i++)
		if (REDUCTIONS_SALLES[i].fichier == fichier)
			off = reduction_chercher(fichier, REDUCTIONS_SALLES[i].salle, numero);
	return off;
}
#endif

// Plan du groupe (salles.pak, salle_fichier.h) : textures réduites de moitié dans ce groupe. La DS le lit ; le vérificateur le fait
// (salle_plan_produire : réductions de reglages_reductions.h, une ligne par salle ou par carte) puis le relit comme la DS.
static u16 plan_demi[NB_TEXTURES_MAX];
static int plan_nb_demi;
#ifdef ZONE_HORS_DS
bool salle_plan_produire;
int salle_envois_sans_pixels;        // textures à envoyer absentes de salles.pak (erreur du construire)
long salle_reduction_pixels(int fichier, int numero) {   // pixels réduits dans reductions.bin, -1 : pas réduite
	return reduction_pixels(fichier, numero);
}
int salle_plan_demi(const u16 **demi) {
	*demi = plan_demi;
	return plan_nb_demi;
}
#endif
static bool plan_reduite(int numero) {
	for (int i = 0; i < plan_nb_demi; i++)
		if (plan_demi[i] == numero)
			return true;
	return false;
}

// Réservée par six textures libnds créées les premières, contiguës au début de la VRAM des textures (leurs pixels de départ,
// le tampon des salles, sont écrasés) : 1024 x 256, 1024 x 128 et 1024 x 16 en 4 bits = 1600 lignes de 256 (200 Ko) : décor
// (DECOR_LIGNES) puis cases des sprites, tailles mesurées plus haut ; puis 1024 x 64, 1024 x 32 et 1024 x 16 = 448 lignes
// (56 Ko) : zone des effets, jusqu'à la fin des banques A et B. libnds ne range alors plus aucune texture (palettes : banque F).
void salle_zone_reserver(void) {
	static const u8 hauteurs[6] = {TEXTURE_SIZE_256, TEXTURE_SIZE_128, TEXTURE_SIZE_16, TEXTURE_SIZE_64, TEXTURE_SIZE_32, TEXTURE_SIZE_16};
	int noms[6];
	u32 fin = 0, fin_cases = 0;
	glGenTextures(6, noms);
	for (int k = 0; k < 6; k++) {
		glBindTexture(0, noms[k]);
		if (!glTexImage2D(0, 0, GL_RGB16, TEXTURE_SIZE_1024, hauteurs[k], 0, 0, salle_tampon))
			break;
		u32 a = (glGetTexParameter() & 0xFFFF) << 3;
		if (k == 0)
			zone_debut = a;
		else if (a != fin)
			break;                   // pas à la suite : la zone s'arrête à la texture précédente
		fin = a + 1024 / 2 * (8u << hauteurs[k]);
		if (k == 2)
			fin_cases = fin;
	}
	glBindTexture(0, 0);
	zone_lignes = fin > zone_debut ? (int)((fin - zone_debut) / ZONE_LIGNE) : 0;
	cases_lignes = fin_cases > zone_debut ? (int)((fin_cases - zone_debut) / ZONE_LIGNE) : zone_lignes;
	decor_lignes = cases_lignes < DECOR_LIGNES ? cases_lignes : DECOR_LIGNES;
#ifdef ZONE_HORS_DS   // vérificateur hors DS : zone sans limite, la hauteur rangée d'un groupe trop grand se lit
	zone_lignes = cases_lignes = decor_lignes = DECOR_LIGNES;
#endif
	vides_oublier();
	salle_zone_effets_vider();
}

int salle_zone_lignes(void) {
	return zone_lignes;
}

#ifdef ZONE_HORS_DS   // vérificateur hors DS : salle seule (plan B) et zone vidée avant chaque mesure (rangement neuf, essai 1)
bool salle_seule;
int salle_groupe_voulu;              // salles reliées sans fondu (voisines) du dernier salle_construire, et leur liste
u16 salle_groupe_liste[5];           // GROUPE_MAX
int salle_groupe_echec;              // cause du refus du groupe (SALLE_VRAM, SALLE_MEMOIRE), SALLE_OK s'il est préparé
int salle_groupe_causes;             // bits (1 << cause) de tous les refus du dernier salle_construire (tampon, VRAM)
void salle_zone_neuve(void) {
	nb_cache = 0;
	cache_carte = -1;
}
// Hauteur de la zone décor : sans limite pour mesurer une salle seule qui déborde, DECOR_LIGNES de la DS (1312) pour les
// groupes, qui sont alors refusés et coupés pour la VRAM exactement comme sur DS (même rangement, même borne).
void salle_zone_hauteur(int lignes) {
	zone_lignes = cases_lignes = decor_lignes = lignes;
}
#endif

int salle_zone_decor_haut(void) {
	int h = 0;
	for (int k = 0; k < nb_cache; k++)
		if (cache[k].y + cache[k].rh > h)
			h = cache[k].y + cache[k].rh;
	return h;
}

// --- MaxRects ----------------------------------------------------------------------------------------------------------
typedef struct { s16 x, y, w, h; } Rect;
#define LIBRES_MAX 1024
static Rect libres[LIBRES_MAX];
static int nb_libres;
static Rect fixe;                    // case fixe de Garian (salle_zone_fixe), w = 0 : aucune ; jamais dans la place libre

static void libre_ajouter(int x, int y, int w, int h) {
	if (nb_libres < LIBRES_MAX)      // liste pleine : place perdue, jamais de recouvrement
		libres[nb_libres++] = (Rect){(s16)x, (s16)y, (s16)w, (s16)h};
}

static bool contenu(const Rect *a, const Rect *b) {
	return a->x >= b->x && a->y >= b->y && a->x + a->w <= b->x + b->w && a->y + a->h <= b->y + b->h;
}

// Retire le rectangle des zones libres : chaque zone touchée est remplacée par ses morceaux autour, puis les zones contenues
// dans une autre sont ôtées (seulement entre nouvelles et anciennes : les anciennes l'ont déjà été entre elles).
static void occuper(int x, int y, int w, int h) {
	int n = nb_libres;
	for (int i = 0; i < n; i++) {
		Rect f = libres[i];
		if (f.w == 0 || x >= f.x + f.w || x + w <= f.x || y >= f.y + f.h || y + h <= f.y)
			continue;
		libres[i].w = 0;
		if (x > f.x) libre_ajouter(f.x, f.y, x - f.x, f.h);
		if (x + w < f.x + f.w) libre_ajouter(x + w, f.y, f.x + f.w - x - w, f.h);
		if (y > f.y) libre_ajouter(f.x, f.y, f.w, y - f.y);
		if (y + h < f.y + f.h) libre_ajouter(f.x, y + h, f.w, f.y + f.h - y - h);
	}
	for (int i = n; i < nb_libres; i++)
		for (int j = 0; j < nb_libres && libres[i].w; j++)
			if (j != i && libres[j].w && contenu(&libres[i], &libres[j]) && (j < n || j < i || !contenu(&libres[j], &libres[i])))
				libres[i].w = 0;
	for (int i = 0; i < n; i++)
		for (int j = n; j < nb_libres && libres[i].w; j++)
			if (libres[j].w && contenu(&libres[i], &libres[j]))
				libres[i].w = 0;
	int k = 0;
	for (int i = 0; i < nb_libres; i++)
		if (libres[i].w)
			libres[k++] = libres[i];
	nb_libres = k;
}

static u32 zone_generation;          // change à chaque rangement de la zone (construire, salle_zone_cases_vider)

// Place libre de salle_zone_cases_vider (zone moins les textures du groupe et la case fixe) : elle ne change qu'au rangement
// (construire) et à la prise de la case fixe ; faite là une fois, puis recopiée à chaque changement de salle du groupe.
static Rect *vides;
static int nb_vides = -1;            // -1 : à refaire

static void vides_oublier(void) {
	free(vides);
	vides = NULL;
	nb_vides = -1;
}

static void vides_faire(void) {
	nb_libres = 1;
	libres[0] = (Rect){0, 0, 256, (s16)cases_lignes};
	for (int k = 0; k < nb_cache; k++)
		occuper(cache[k].x, cache[k].y, cache[k].rw, cache[k].rh);
	if (fixe.w)
		occuper(fixe.x, fixe.y, fixe.w, fixe.h);
	vides_oublier();
	vides = (Rect *)malloc(sizeof(Rect) * nb_libres);   // pas de mémoire : refaite à chaque changement de salle, comme avant
	if (vides) {
		memcpy(vides, libres, sizeof(Rect) * nb_libres);
		nb_vides = nb_libres;
	}
}

// Fin de construire : place libre des changements de salle faite pendant le chargement ; celle du rangement reste en place.
static void vides_preparer(void) {
	vides_oublier();
	int n = nb_libres;
	Rect *garde = (Rect *)malloc(sizeof(Rect) * n);
	if (!garde)
		return;
	memcpy(garde, libres, sizeof(Rect) * n);
	vides_faire();
	memcpy(libres, garde, sizeof(Rect) * n);
	nb_libres = n;
	free(garde);
}

// Case fixe de Garian (fil « Vérifier les zones VRAM de Garian et l'oiseau »). Saturn : Garian a sa place fixe en VRAM
// VDP1, 0x48000, juste après les textures de la carte (0x08000-0x477FF), et seule son image courante y est recopiée. Ici : prise
// une fois au chargement de garian.dss, en bas à gauche de la zone, sous le décor (DECOR_LIGNES) ; jamais remise dans la place
// libre : ni le rangement (construire) ni le changement de salle (salle_zone_cases_vider) ne la donnent à une texture ou à un PNJ.
// Place : décor + cases d'une salle montent au plus à la ligne 1432, la case commence à 1509.
bool salle_zone_fixe(int w, int h, u16 *x, u16 *y) {
	if (!fixe.w) {
		if (w > 256 || cases_lignes - h < decor_lignes)
			return false;
		fixe = (Rect){0, (s16)(cases_lignes - h), (s16)w, (s16)h};
		occuper(fixe.x, fixe.y, fixe.w, fixe.h);
		vides_oublier();
	} else if (w > fixe.w || h > fixe.h) {
		return false;
	}
	*x = (u16)fixe.x;
	*y = (u16)fixe.y;
	return true;
}

static bool placer(Place *p) {
	int best = -1, k1 = 0x7FFFFFFF, k2 = 0;
	for (int i = 0; i < nb_libres; i++) {
		const Rect *f = &libres[i];
		if (p->rw > f->w || p->rh > f->h)
			continue;
		int a = f->y + p->rh, b = f->w - p->rw < f->h - p->rh ? f->w - p->rw : f->h - p->rh;
		if (a < k1 || (a == k1 && b < k2))
			best = i, k1 = a, k2 = b;
	}
	if (best < 0)
		return false;
	p->x = libres[best].x;
	p->y = libres[best].y;
	occuper(p->x, p->y, p->rw, p->rh);
	int ch = 0;
	while ((8 << ch) < p->rh && ch < 7)
		ch++;
	p->fmt = ((zone_debut + p->y * ZONE_LIGNE) >> 3) | (TEXTURE_SIZE_256 << 20) | (ch << 23) | (GL_RGB16 << 26)
	       | GL_TEXTURE_COLOR0_TRANSPARENT | TEXGEN_TEXCOORD;
	p->du = (s16)((p->x + p->bg) * 16);
	return true;
}

// Dessin (rendu.c) : texture k de la zone (Salle.ids) choisie pour les faces suivantes ; du et demi pour leurs uv.
void salle_texture_lier(int k, s16 *du, int *demi) {
	const Place *p = &cache[k < nb_cache ? k : 0];
	GFX_TEX_FORMAT = p->fmt;
	GFX_PAL_FORMAT = pal_fmt[p->pal];
	// GFX_TEX_FORMAT écrit sans libnds : sa texture « liée » n'est plus celle du moteur 3D. Remise à « aucune », pour que le
	// glBindTexture suivant (sprites.c) écrive de nouveau son format, même si c'est la texture que libnds croyait déjà liée.
	glGlob->activeTexture = 0;
	*du = p->du;
	*demi = p->demi;
}

// Envois au retour vertical (comme sprites_vblank, sprites.c) : la copie dans la zone, glColorTableEXT et glDeleteTextures de
// libnds donnent la VRAM au processeur le temps de la copie ; pendant l'image, la vraie DS dessine alors des lignes noires.
// Suppressions : porteurs des palettes quittées (autre carte, ou absentes du nouveau groupe), au prochain retour vertical.
static int a_supprimer[2 * NB_TEXTURES_MAX];
static int nb_a_supprimer;

static void supprimer(int *ids, int n) {
	if (nb_a_supprimer + n <= (int)(sizeof(a_supprimer) / sizeof(a_supprimer[0]))) {
		memcpy(a_supprimer + nb_a_supprimer, ids, n * sizeof(int));
		nb_a_supprimer += n;
	} else
		glDeleteTextures(n, ids);   // trop de textures quittées dans la même image : supprimées tout de suite
}

// Octets du rectangle de la place p dans passage : chaque ligne en mots de 4 pixels (16 bits), commencée au pixel x & 3 du
// mot, comme dans la zone (les écritures en VRAM se font par 16 bits au moins).
static u32 ligne_octets(const Place *p) {
	return (u32)(((p->x & 3) + p->rw + 3) >> 2) * 2;
}

static u32 taille_pixels(const Place *p) {
	return (ligne_octets(p) * p->rh + 3) & ~3u;
}

// Pixels d'une texture (salles.pak : format de la carte, 4 bits par pixel, pixel gauche dans les bits hauts ; réduite : déjà
// réduite au construire) au pak + off, lus ligne par ligne (lecture suivie, sans tampon de la texture entière) dans d : le
// rectangle de la place p (bords recopiés), lignes de ligne_octets(p), pixel gauche dans les bits bas (format DS). Pak illisible :
// pixels à 0, comme l'export.
#define LIGNE_MAX 64                 // octets d'une ligne de la plus large texture (128 pixels, 0x060191B8 ; carte 028 n° 68)
static void pixels_lire(u32 off, const DsvTexture *t, const Place *p, u8 *d) {
	const int w = t->largeur >> p->demi, h = t->hauteur >> p->demi, ph = p->x & 3, lw = w / 2;
	const u32 lo = ligne_octets(p);
	u8 img[LIGNE_MAX];
	memset(img, 0, sizeof(img));
	for (int r = 0; r < p->rh; r++) {
		if (r < h && (lw > LIGNE_MAX || !off || !(r ? salle_pak_suite(img, (u32)lw) : salle_pak_lire(img, off, (u32)lw)))) {
			memset(img, 0, sizeof(img));
			off = 0;   // pak illisible : le reste à 0
		}
		u8 *l = d + r * lo;   // r >= h : dernière ligne recopiée (bord du bas)
		memset(l, 0, lo);
		for (int c = 0; c < p->rw; c++) {
			int x = c - p->bg;
			x = x < 0 ? 0 : x >= w ? w - 1 : x;
			const int i = ph + c;
			l[i >> 1] |= (u8)(((img[x >> 1] >> ((x & 1) ? 0 : 4)) & 15) << ((i & 1) * 4));
		}
	}
}

#if SALLE_SECOURS || defined(ZONE_HORS_DS)
static long pixels_position(int numero) {   // pixels dans le fichier de la carte (descripteur [a][c] en 0x0607F800 + 4 x n°)
	return (long)(rd16s(0x0607F800u + 4 * numero) & 0xFFFC) * 8 - 0x7800;
}

// Texture de la carte sans pixel de couleur 0 (que le VDP1 ne peint pas) : salle_ram.c ne découpe une face du décor que sous
// une face entièrement opaque. Pixels lus dans le fichier de la carte (comme pixels_lire) ; résultat gardé tant que la carte reste.
#ifdef ZONE_HORS_DS   // fichiers entiers du disque (ceux de la ROM n'ont plus l'image des textures des cartes : construire.sh)
#ifdef DISQUE_HORS_DS
#define DISQUE DISQUE_HORS_DS
#else
#define DISQUE "ds/nitrofiles/disque/PROGRAM."
#endif
#else
#define DISQUE "nitro:/disque/PROGRAM."
#endif
#define TEXTURES_CARTE 512   // descripteurs de la carte (0x0607F800, 0x800 octets)
static FILE *opaque_f;   // fichier de la carte ouvert par salle_texture_opaque jusqu'à salle_textures_fermer
bool salle_texture_opaque(int fichier, int numero) {
	static int carte = -1;
	static u8 connu[TEXTURES_CARTE / 8], opaque[TEXTURES_CARTE / 8];
	if (numero < 0 || numero >= TEXTURES_CARTE)
		return false;
	if (fichier != carte) {
		memset(connu, 0, sizeof(connu));
		salle_textures_fermer();
		carte = fichier;
	}
	const u8 bit = (u8)(1 << (numero & 7));
	if (connu[numero >> 3] & bit)
		return opaque[numero >> 3] & bit;
	u32 c = rd16s(0x0607F800u + 4 * numero + 2) & 0xFFFF;   // comme salle_ram.c taille_texture
	size_t n = (size_t)((((c >> 6) & 15) + 1) * 8 * ((c & 63) + 1) * 2 / 2);
	long off = pixels_position(numero);
	if (!opaque_f) {
#ifdef ZONE_HORS_DS
		char chemin[600];   // DISQUE_HORS_DS : chemin complet du dossier du disque
#else
		char chemin[40];
#endif
		chemin_numero(chemin, sizeof(chemin), DISQUE, (uint32_t)fichier, "");
		opaque_f = fopen(chemin, "rb");
	}
	bool ok = opaque_f && off >= 0 && fseek(opaque_f, off, SEEK_SET) == 0;
	u8 l[256];
	while (ok && n) {
		size_t k = n < sizeof(l) ? n : sizeof(l);
		ok = fread(l, 1, k, opaque_f) == k;
		for (size_t i = 0; ok && i < k; i++)
			ok = (l[i] & 0xF0) && (l[i] & 0x0F);
		n -= k;
	}
	connu[numero >> 3] |= bit;
	if (ok)
		opaque[numero >> 3] |= bit;
	else
		opaque[numero >> 3] &= (u8)~bit;
	return ok;
}
void salle_textures_fermer(void) {
	if (opaque_f)
		fclose(opaque_f);
	opaque_f = NULL;
}
#endif

// Palette du jeu (0..255) d'une texture de la carte : descripteur [a][c] en 0x0607F800 + 4 x n°, comme salle_ram.c.
static int palette_jeu(int numero) {
	u32 a = rd16s(0x0607F800u + 4 * numero) & 0xFFFF, c = rd16s(0x0607F800u + 4 * numero + 2) & 0xFFFF;
	return ((c >> 10) | ((a & 3) << 6)) & 0xFF;
}

// --- Groupe de salles préparées ------------------------------------------------------------------------------------------
// Tampon : les salles du groupe à la suite (forme DSV2 de salle_ram.c, puis la place dans la zone de leurs textures), puis la liste des
// textures à envoyer en VRAM. Pixels : convertis par salle_pixels_preparer dans passage, juste avant leur envoi.

#define BORD_MAX 16                  // bord recopié le plus large (pixels)
#define GROUPE_MAX 5                 // salles préparées ensemble au plus (portes : 012, 015, 079 ; scripts : 082, 100 en ont 5, 024 plus)
#ifdef ZONE_HORS_DS
_Static_assert(GROUPE_MAX == sizeof(salle_groupe_liste) / sizeof(u16), "salle_groupe_liste");
#endif
#define SALLES_JEU A(0x06020348u)       // salle globale -> carte - 8 (+0), salle dans la carte (+1)

typedef struct {
	u16 place;                       // texture de la zone (cache)
	const DsvTexture *t;
	const u16 *palette;
	u32 pixels;                      // position dans salles.pak (0 : absente, pixels à 0), puis (une fois convertie) dans passage
} Envoi;

static Salle salles[GROUPE_MAX];
static int nb_salles;
static Envoi *envois;
static int nb_envois, nb_envoyees, nb_converties;
static int envois_fichier;           // PROGRAM.0xx de la carte du groupe

// Zone de passage des pixels : remplie hors retour vertical (salle_pixels_preparer), vidée par salle_vblank. 16 Ko : deux fois
// la plus grande texture du jeu au format DS (8 Ko, 028_00), mesure.
#define PASSAGE_TAILLE (16 * 1024)
static u8 passage[PASSAGE_TAILLE] __attribute__((aligned(32)));
static u32 passage_pos;
typedef struct {                     // travail du rangement de construire, posé sur passage
	Place nv[NB_TEXTURES_MAX];
	u16 nv_tex[NB_TEXTURES_MAX], ordre[NB_TEXTURES_MAX];
	u8 nv_salle[NB_TEXTURES_MAX], nv_vue[NB_TEXTURES_MAX];
} Rangement;
_Static_assert(sizeof(Rangement) <= PASSAGE_TAILLE, "rangement plus grand que passage");

Salle *salle_preparee(int g) {
	for (int i = 0; i < nb_salles; i++)
		if (salles[i].globale == g)
			return &salles[i];
	return NULL;
}

int salle_nb_preparees(void) {
	return nb_salles;
}

bool salle_prete(const Salle *s) {
	return nb_envoyees >= s->envois_requis;
}

bool salle_envois_finis(void) {
	return nb_envoyees >= nb_envois;
}

// Textures pas encore copiées (groupe quitté avant la fin des envois, ou tampon pris par le titre) : restent absentes de la zone
// (presente à 0), un groupe suivant les renverra.
void salle_oublier(void) {
	nb_salles = nb_envois = nb_envoyees = nb_converties = 0;
	passage_pos = 0;
}

#ifdef ZONE_HORS_DS
// Salles où le jeu passe sans fondu depuis g, de proche en proche, dans la même carte : g d'abord, puis les plus proches (liens de
// liens_salles.h : portes mode 4 et changements de salle mode 4 des scripts, dans le sens du passage). GROUPE_MAX au plus.
// Vérificateur seulement : la DS lit la liste gardée dans le plan du groupe (salles.pak).
static int voisines(int carte, int g, u16 *liste) {
	int n = 1;
	liste[0] = g;
	for (int k = 0; k < n; k++)
		for (int l = 0; l < LIENS_SALLES_NB; l++) {
			if (liens_salles[l][0] != liste[k])
				continue;
			int v = liens_salles[l][1];
			if ((int)rd8(SALLES_JEU + 8 * v) != carte)
				continue;
			bool deja = false;
			for (int i = 0; i < n; i++)
				deja |= liste[i] == v;
			if (!deja && n < GROUPE_MAX)
				liste[n++] = v;
		}
	return n;
}
#endif

// Construit les nb premières salles de liste ; false si le tampon est trop petit (salle_echec, salle_taille).
static bool construire(int carte, const u16 *liste, int nb) {
	u8 *b = tampon;
	u32 off = 0;
	nb_salles = nb_envois = nb_envoyees = nb_converties = 0;
	passage_pos = 0;
	envois_fichier = carte + 8;
#ifdef ZONE_HORS_DS
	if (salle_plan_produire)
		plan_nb_demi = 0;
#endif
	// la plus grosse salle d'abord : le travail de sa construction (fin du tampon) passe avant que les autres ne prennent la place
	// (015 : 05, 04, 02, 01, 03 -> pic 154,6 Ko au lieu de 172 dans l'ordre des portes ; outils/diagnostic/harnais_decor)
	// Sans SALLE_SECOURS (fichiers seuls) : ordre de la liste, sur DS comme dans le vérificateur.
	int ordre_c[GROUPE_MAX], faces[GROUPE_MAX];
	for (int i = 0; i < nb; i++) {
#if SALLE_SECOURS
		faces[i] = salle_ram_faces(rd8(SALLES_JEU + 8 * liste[i] + 1));
#else
		faces[i] = 0;   // fichiers seuls : rien n'est construit en fin de tampon, l'ordre ne change pas le pic
#endif
		int k = i;
		while (k > 0 && faces[ordre_c[k - 1]] < faces[i]) {
			ordre_c[k] = ordre_c[k - 1];
			k--;
		}
		ordre_c[k] = i;
	}
	// Décor commun (docs/chargement_salles.md §6) : une salle dont la partie décor (DsrEnTete.decor, mêmes nombres dans l'en-tête)
	// est celle d'une salle du groupe déjà lue ne lit que son en-tête, ses quads de modèles, ses modèles, ses acteurs et ses
	// sommets directs ; tout le reste (quads du décor, entrées, poses, textures, palettes, places, boîtes) est celui de cette salle.
	// Ses quads de modèles sont posés à un multiple de sizeof(DsvQuad) après les quads de l'autre : mêmes n° de quads pour le
	// décor, DsvModele.debut et nb_quads_decor recalés (rendu.c inchangé).
	int partage[GROUPE_MAX];         // salle du groupe dont celle-ci prend le décor, -1 : aucune
	u32 decor_emp[GROUPE_MAX];
	for (int o = 0; o < nb; o++) {
		int i = ordre_c[o];
		Salle *s = &salles[i];
		memset(s, 0, sizeof(*s));
		partage[i] = -1;
		decor_emp[i] = 0;
		u32 taille = 0;
		const int sl = rd8(SALLES_JEU + 8 * liste[i] + 1);
		// salle faite au construire (salle_fichier.h) ; absente ou données changées par le jeu : construite ici (secours)
		DsrEnTete e;
		DsvEnTete h;
		int r = salle_fichier_ouvrir(carte + 8, sl, &e);
		if (r == SALLE_OK && !salle_fichier_lire((u8 *)&h, 0, sizeof(h)))
			r = SALLE_FORMAT;
		int a = -1;
		for (int p = 0; r == SALLE_OK && e.decor && p < o && a < 0; p++) {
			const int j = ordre_c[p];
			const DsvEnTete *ha = salles[j].et;
			if (partage[j] < 0 && decor_emp[j] == e.decor && ha->nb_quads_decor == h.nb_quads_decor && ha->echelle == h.echelle
			    && ha->nb_decor == h.nb_decor && ha->nb_poses == h.nb_poses && ha->nb_textures == h.nb_textures
			    && ha->nb_palettes == h.nb_palettes)
				a = j;
		}
		if (a >= 0) {
			const Salle *sa = &salles[a];
			const u32 k = h.nb_quads_decor, debut = h.off_quads + sizeof(DsvQuad) * k;
			const u32 propre = h.off_decor > debut ? h.off_decor - debut : 0;   // quads des modèles, modèles, acteurs, sommets directs
			u8 *d = b + off;
			const u8 *base = (const u8 *)sa->quads;
			const u32 k2 = (u32)(d + sizeof(DsvEnTete) - base + sizeof(DsvQuad) - 1) / sizeof(DsvQuad);
			u8 *m = (u8 *)base + sizeof(DsvQuad) * k2;
			taille = (u32)(m + propre - d);
			if (off + taille > TAMPON_SALLE || k2 + (h.nb_quads - k) > 0xFFFF)
				r = SALLE_MEMOIRE;
			else if (!salle_fichier_lire(m, debut, propre))
				r = SALLE_FORMAT;
			else {
				h.nb_quads = (u16)(k2 + h.nb_quads - k);
				h.nb_quads_decor = (u16)k2;   // sommets directs indexés depuis le 1er quad de modèle (rendu.c)
				memcpy(d, &h, sizeof(h));
				DsvModele *md = (DsvModele *)(m + (h.off_modeles - debut));
				for (int q = 0; q < h.nb_modeles; q++)
					md[q].debut = (u16)(md[q].debut + k2 - k);
				*s = *sa;
				s->donnees = d;
				s->et = (const DsvEnTete *)d;
				s->modeles = md;
				s->acteurs = (const DsvActeur *)(m + (h.off_acteurs - debut));
				s->sommets_directs = (const u8 *)(s->acteurs + h.nb_acteurs);
				s->globale = liste[i];
				partage[i] = a;
				salle_fichier_fermer();
				salle_fichiers_lus++;
				off = (off + taille + 3) & ~3u;
				nb_salles++;
				continue;
			}
		} else if (r == SALLE_OK) {
			taille = e.taille;
			if (e.taille > TAMPON_SALLE - off)
				r = SALLE_MEMOIRE;
			else if (!salle_fichier_lire(b + off, 0, e.taille))
				r = SALLE_FORMAT;
		}
		salle_fichier_fermer();
		if (r == SALLE_OK) {
			salle_fichiers_lus++;
			decor_emp[i] = e.decor;
		} else if (r == SALLE_MEMOIRE) {   // reste du tampon trop petit : la construire ici en prendrait plus (travail en fin de tampon)
			salle_secours_cause[2]++;
			salle_secours_derniere = (u32)(carte + 8) * 100 + (u32)sl;
		} else {
			salle_fichiers_secours++;
			salle_secours_cause[r == SALLE_ABSENT ? 0 : 1]++;
			salle_secours_derniere = (u32)(carte + 8) * 100 + (u32)sl;
#if SALLE_SECOURS || defined(ZONE_HORS_DS)
			r = salle_ram_construire(b + off, TAMPON_SALLE - off, carte, sl, &taille);
			salle_textures_fermer();   // résultats gardés : les salles suivantes de la carte relisent rarement le fichier
#endif   // sinon : salle pas affichée (salle_echec), alerte « secours » de perf.txt avec sa cause
		}
		if (r != SALLE_OK) {
			salle_echec = r;
			salle_taille = off + taille;
			return false;
		}
		u8 *d = b + off;
		const DsvEnTete *et = (const DsvEnTete *)d;
		s->donnees = d;
		s->et = et;
		s->textures = (const DsvTexture *)(d + et->off_textures);
		s->palettes = (const u16 *)(d + et->off_palettes);
		s->quads = (const DsvQuad *)(d + et->off_quads);
		s->modeles = (const DsvModele *)(d + et->off_modeles);
		s->acteurs = (const DsvActeur *)(d + et->off_acteurs);
		s->sommets_directs = d + et->off_acteurs + sizeof(DsvActeur) * et->nb_acteurs;
		s->numeros = (const u16 *)(d + et->off_textures - ((2 * et->nb_textures + 3) & ~3u));   // juste avant les textures
		s->decor = (const u32 *)(d + et->off_decor);
		s->poses = (const s16 (*)[3])(d + et->off_poses);
		s->nb_decor = et->nb_decor;
		s->nb_ids = et->nb_textures < NB_TEXTURES_MAX ? et->nb_textures : NB_TEXTURES_MAX;
		s->globale = liste[i];
		off = (off + taille + 3) & ~3u;
		s->ids = (int *)(b + off);
		off += sizeof(int) * s->nb_ids;
		int nd = s->nb_decor;
		s->nb_boites = (nd + SALLE_BLOC - 1) / SALLE_BLOC;
		if (s->nb_boites > SALLE_BLOCS_MAX)
			s->nb_boites = 0;   // salle trop grande : pas d'élimination
		if (off + sizeof(SalleBoite) * s->nb_boites > TAMPON_SALLE) {
			salle_echec = SALLE_MEMOIRE;
			salle_taille = off + sizeof(SalleBoite) * s->nb_boites;
			return false;
		}
		SalleBoite *bx = (SalleBoite *)(b + off);
		s->boites = bx;
		off += sizeof(SalleBoite) * s->nb_boites;
		// centre du décor (premier sommet de chaque face posée), pour placer la caméra au départ ; boîtes des blocs (rendu.c)
		s32 c[3] = {0, 0, 0}, mn[3], mx[3];
		s16 rangs[DSV_DECOR_RANGS][3];
		salle_rangs(et->echelle, rangs);
		for (int q = 0; q < nd; q++) {
			DsvQuad f;
			salle_decor_quad(s->quads, s->poses, (const s16 (*)[3])rangs, s->decor[q], &f);
			for (int k = 0; k < 3; k++)
				c[k] += f.s[0][k];
			if (q % SALLE_BLOC == 0)
				for (int k = 0; k < 3; k++) {
					mn[k] = 32767;
					mx[k] = -32768;
				}
			for (int v = 0; v < 4; v++)
				for (int k = 0; k < 3; k++) {
					if (f.s[v][k] < mn[k]) mn[k] = f.s[v][k];
					if (f.s[v][k] > mx[k]) mx[k] = f.s[v][k];
				}
			if (s->nb_boites && (q % SALLE_BLOC == SALLE_BLOC - 1 || q == nd - 1)) {
				SalleBoite *o = &bx[q / SALLE_BLOC];
				const bool grande = mx[0] - mn[0] > 32767 || mx[1] - mn[1] > 32767 || mx[2] - mn[2] > 32767;
				o->x = (s16)mn[0]; o->y = (s16)mn[1]; o->z = (s16)mn[2];
				o->l = grande ? -1 : (s16)(mx[0] - mn[0]); o->h = (s16)(mx[1] - mn[1]); o->p = (s16)(mx[2] - mn[2]);
			}
		}
		for (int k = 0; k < 3; k++)
			s->centre[k] = nd ? (c[k] / nd) >> et->echelle : 0;
		nb_salles++;
	}

	// textures du groupe : chacune une fois (même n° = même image et même palette dans toute la carte) ; s->ids = place dans nv.
	// Travail du rangement dans passage (docs/ram.md) : libre pendant construire, salle_construire a appelé
	// salle_oublier (nb_envoyees = nb_converties = passage_pos = 0 : salle_vblank n'y lit rien) et salle_pixels_preparer ne
	// tourne que dans la boucle de main.c ; les envois lisent ensuite cache, pas nv.
	Rangement *rg = (Rangement *)passage;
	Place *nv = rg->nv;
	u8 *nv_salle = rg->nv_salle, *nv_vue = rg->nv_vue;
	u16 *nv_tex = rg->nv_tex, *ordre = rg->ordre;
	static u8 pal_utile[SALLE_PALETTES];
	int nb_nv = 0, fin[GROUPE_MAX];
	for (int i = 0; i < nb_salles; i++) {
		Salle *s = &salles[i];
		if (partage[i] >= 0) {           // textures et places de la salle dont elle prend le décor (mêmes n°)
			fin[i] = nb_nv;
			continue;
		}
#ifdef ZONE_HORS_DS
		const int ligne = reduction_ligne(envois_fichier, rd8(SALLES_JEU + 8 * s->globale + 1));
#endif
		for (int j = 0; j < s->nb_ids; j++) {
			u16 numero = s->numeros[j];
			int k = 0;
			while (k < nb_nv && nv[k].numero != numero)
				k++;
			if (k == nb_nv) {
				if (nb_nv >= NB_TEXTURES_MAX) {
					salle_echec = SALLE_VRAM;
					return false;
				}
				Place *p = &nv[nb_nv++];
				memset(p, 0, sizeof(*p));
				p->numero = numero;
				p->pal = (u8)palette_jeu(numero);   // lu maintenant : descripteurs de la carte du groupe
				p->demi = 0;
				p->bd = p->bb = 1;
				nv_salle[k] = (u8)i;
				nv_tex[k] = (u16)j;
				nv_vue[k] = 0;
			}
			// réduite si une salle du groupe la réduit : une seule taille par texture dans la zone (plan du groupe)
#ifdef ZONE_HORS_DS
			if (salle_plan_produire && !nv[k].demi && reduction_chercher(envois_fichier, ligne, numero) >= 0) {
				nv[k].demi = 1;
				plan_demi[plan_nb_demi++] = numero;   // au plus une fois par texture du groupe (NB_TEXTURES_MAX)
			}
#endif
			if (plan_reduite(numero))
				nv[k].demi = 1;
			pal_base[nv[k].pal] = s->palettes + 16 * s->textures[j].palette - (const u16 *)tampon;
			s->ids[j] = k;
		}
		fin[i] = nb_nv;
	}
	for (int i = 0; i < nb_salles; i++) {   // après la taille (demi) de toutes les textures du groupe
		Salle *s = &salles[i];
		// bords : dépassement des uv des faces de la salle (décor et modèles, 1/16 de texel), à l'échelle de la texture rangée ;
		// décor commun : quads de ses modèles seulement (le décor est compté avec la salle qui le porte)
		for (int q = partage[i] >= 0 ? s->et->nb_quads_decor : 0; q < s->et->nb_quads; q++) {
			const DsvQuad *dq = &s->quads[q];
			if (dq->texture >= s->nb_ids)
				continue;
			int k = s->ids[dq->texture];
			Place *p = &nv[k];
			const DsvTexture *t = &salles[nv_salle[k]].textures[nv_tex[k]];
			int d = p->demi, w = t->largeur >> d, h = t->hauteur >> d;
			nv_vue[k] = 1;
			for (int c = 0; c < 4; c++) {
				int ug = dq->uv[c][0] >> d, ud = (dq->uv[c][0] + d) >> d, vb = (dq->uv[c][1] + d) >> d;
				// à droite et en bas, la DS lit le texel de la coordonnée elle-même : u = 34,0 au bord du quad élargi lit la
				// colonne 34 (cas propre à la DS : la Saturn n'élargit pas ses faces). Bord = partie entière du dépassement + 1.
				int bg = (-ug + 15) >> 4, bd = (ud >> 4) - w + 1, bb = (vb >> 4) - h + 1;
				if (bg > p->bg) p->bg = (u8)(bg < BORD_MAX ? bg : BORD_MAX);
				if (bd > p->bd) p->bd = (u8)(bd < BORD_MAX ? bd : BORD_MAX);
				if (bb > p->bb) p->bb = (u8)(bb < BORD_MAX ? bb : BORD_MAX);
			}
		}
	}
	// textures sans face (images d'une animation, que rendu.c met à la place de la texture de base) : bords des textures de même
	// taille qui ont des faces
	for (int k = 0; k < nb_nv; k++) {
		if (nv_vue[k])
			continue;
		const DsvTexture *t = &salles[nv_salle[k]].textures[nv_tex[k]];
		for (int m = 0; m < nb_nv; m++) {
			const DsvTexture *u = &salles[nv_salle[m]].textures[nv_tex[m]];
			if (!nv_vue[m] || u->largeur != t->largeur || u->hauteur != t->hauteur || nv[m].demi != nv[k].demi)
				continue;
			if (nv[m].bg > nv[k].bg) nv[k].bg = nv[m].bg;
			if (nv[m].bd > nv[k].bd) nv[k].bd = nv[m].bd;
			if (nv[m].bb > nv[k].bb) nv[k].bb = nv[m].bb;
		}
	}
	for (int k = 0; k < nb_nv; k++) {
		const DsvTexture *t = &salles[nv_salle[k]].textures[nv_tex[k]];
		nv[k].rw = nv[k].bg + (t->largeur >> nv[k].demi) + nv[k].bd;
		nv[k].rh = (t->hauteur >> nv[k].demi) + nv[k].bb;
	}

	// rangement : les textures déjà dans la zone gardent leur place si leurs bords suffisent, les autres vont dans la place
	// libre ; si elles ne tiennent pas, la zone est vidée et tout le groupe rangé de nouveau
	zone_generation++;   // place libre refaite : les cases des sprites (salle_zone_case) sont perdues
	for (int essai = 0; ; essai++) {
		nb_libres = 1;
		libres[0] = (Rect){0, 0, 256, (s16)decor_lignes};
		int n = 0;
		for (int k = 0; k < nb_nv; k++) {
			Place *p = &nv[k];
			int c = 0;
			while (essai == 0 && c < nb_cache && cache[c].numero != p->numero)
				c++;
			if (essai == 0 && c < nb_cache && cache[c].presente && cache[c].demi == p->demi && cache[c].bg >= p->bg
			    && cache[c].bd >= p->bd && cache[c].bb >= p->bb) {
				*p = cache[c];
				occuper(p->x, p->y, p->rw, p->rh);
				continue;
			}
			p->presente = 0;
			// par aire décroissante (tri par insertion, stable)
			int a = p->rw * p->rh, m = n++;
			while (m > 0 && nv[ordre[m - 1]].rw * nv[ordre[m - 1]].rh < a) {
				ordre[m] = ordre[m - 1];
				m--;
			}
			ordre[m] = (u16)k;
		}
		int m = 0;
		while (m < n && placer(&nv[ordre[m]]))
			m++;
		if (m == n) {
			if (cases_lignes > decor_lignes) {   // lignes des cases seulement, après le décor, moins la case de Garian
				libre_ajouter(0, decor_lignes, 256, cases_lignes - decor_lignes);
				if (fixe.w)
					occuper(fixe.x, fixe.y, fixe.w, fixe.h);
			}
			break;
		}
		if (essai == 1) {
			salle_echec = SALLE_VRAM;   // le groupe ne tient pas dans la zone (salle_construire essaie alors la salle seule)
			salle_taille = decor_lignes;
			return false;
		}
	}

	// envois : textures absentes de la zone, salle par salle (celles de la 1re salle d'abord). Pixels : salles.pak.
	envois = (Envoi *)(b + off);
	for (int i = 0, k = 0; i < nb_salles; i++) {
		for (; k < fin[i]; k++) {
			if (nv[k].presente)
				continue;
			if (off + sizeof(Envoi) * (nb_envois + 1) > TAMPON_SALLE) {
				salle_echec = SALLE_MEMOIRE;
				salle_taille = off + sizeof(Envoi) * (nb_envois + 1);
				return false;
			}
			const Salle *s = &salles[nv_salle[k]];
			Envoi *v = &envois[nb_envois++];
			v->place = (u16)k;
			v->t = &s->textures[nv_tex[k]];
			v->palette = s->palettes + 16 * v->t->palette;
			v->pixels = salle_pak_pixels(envois_fichier, nv[k].numero, nv[k].demi);
#ifdef ZONE_HORS_DS
			if (!v->pixels)
				salle_envois_sans_pixels++;
#endif
		}
		salles[i].envois_requis = nb_envois;
	}
	for (int i = 0; i < nb_salles; i++)
		if (partage[i] >= 0)
			salles[i].envois_requis = salles[partage[i]].envois_requis;
	off += sizeof(Envoi) * nb_envois;
	salle_taille = off;

	// nouveau contenu de la zone ; porteurs des palettes qui ne servent plus supprimés
	memcpy(cache, nv, sizeof(Place) * nb_nv);
	nb_cache = nb_nv;
#if PERF
	perf_textures_groupe = (u32)nb_nv;   // audit RAM : union mesurée contre NB_TEXTURES_MAX
#endif
	vides_preparer();
	memset(pal_utile, 0, sizeof(pal_utile));
	for (int k = 0; k < nb_cache; k++)
		pal_utile[cache[k].pal] = 1;
	for (int p = 0; p < SALLE_PALETTES; p++)
		if (pal_nom[p] >= 0 && !pal_utile[p]) {
			supprimer(&pal_nom[p], 1);
			pal_nom[p] = -1;
		}
	return true;
}

// Groupe de la salle g : ses voisines sans fondu, les plus proches d'abord, autant qu'il en tient dans le tampon et la zone décor.
// Le vérificateur essaie de nb à 1 salles (un groupe trop grand garde les premières) et écrit le résultat (plan) ; la DS prépare
// directement les salles du plan (les autres seront reconstruites au passage). Essais suivants sur DS : seulement si le plan ne
// tient plus (zone occupée autrement que dans le vérificateur), comme avant.
bool salle_construire(int carte, int g) {
	salle_oublier();
	salle_echec = SALLE_OK;
	salle_taille = 0;
	module_titre_perdu();
	if (carte != cache_carte) {
		nb_cache = 0;
		vides_oublier();
		cache_carte = carte;
		for (int p = 0; p < SALLE_PALETTES; p++)
			if (pal_nom[p] >= 0) {
				supprimer(&pal_nom[p], 1);
				pal_nom[p] = -1;
			}
	}
	u16 liste[GROUPE_MAX];
	int nb;
#ifdef ZONE_HORS_DS
	if (salle_plan_produire) {   // vérificateur : le plan est fait ici (voisines, essais), puis écrit dans salles.pak
		nb = salle_seule ? 1 : voisines(carte, g, liste);
		liste[0] = (u16)g;
	} else
#endif
	{   // plan du groupe fait au construire : salles gardées (tampon et VRAM déjà essayés), textures réduites
		nb = salle_pak_plan(carte + 8, rd8(SALLES_JEU + 8 * g + 1), liste, plan_demi, &plan_nb_demi);
		if (nb < 1 || nb > GROUPE_MAX || liste[0] != g) {   // pas de plan (pak abîmé) : salle seule, taille réelle
			nb = 1;
			liste[0] = (u16)g;
			plan_nb_demi = 0;
		}
	}
#ifdef ZONE_HORS_DS
	salle_groupe_voulu = nb;
	salle_groupe_echec = SALLE_OK;
	salle_groupe_causes = 0;
	memcpy(salle_groupe_liste, liste, sizeof(u16) * nb);
#endif
	for (; nb >= 1; nb--) {
		if (construire(carte, liste, nb))
			return true;
		salle_oublier();
#ifdef ZONE_HORS_DS
		if (salle_groupe_echec == SALLE_OK)
			salle_groupe_echec = salle_echec;   // cause du refus du groupe entier
		salle_groupe_causes |= 1 << salle_echec;
#endif
		if (nb > 1)
			salle_echec = SALLE_OK;
	}
	return false;
}

// Le moteur 3D commence l'image suivante 48 lignes avant la ligne 0, soit à la ligne 263 - 48 = 215 (GBATEK, « 3D Rendering »)
// [non mesuré]. Les copies s'arrêtent avant ; le reste attend le retour vertical suivant (salle pas affichée d'ici là).

// Hors retour vertical (main.c, avant swiWaitForVBlank) : pixels des prochaines textures à envoyer convertis dans passage,
// tant qu'il y a la place ; passage repart du début quand tout ce qu'il contenait est en VRAM.
void salle_pixels_preparer(void) {
	if (nb_envoyees == nb_converties)
		passage_pos = 0;
	while (nb_converties < nb_envois) {
		Envoi *v = &envois[nb_converties];
		const Place *p = &cache[v->place];
		u32 n = taille_pixels(p);
		if (passage_pos + n > PASSAGE_TAILLE)
			break;
		pixels_lire(v->pixels, v->t, p, passage + passage_pos);
		v->pixels = passage_pos;
		passage_pos += n;
		nb_converties++;
	}
	DC_FlushRange(passage, passage_pos);
}

// Rectangle de p copié dans la zone (banques A et B en mode LCD) : mots de 16 bits, le premier et le dernier de chaque ligne
// mélangés avec la VRAM pour ne pas toucher aux pixels voisins.
static int copier_rect(int x, int y, int rw, int rh, const u8 *src, int r0) {   // lignes r0.. tant que salle_fenetre() ; renvoie la suivante
	int ph = x & 3, n = ((ph + rw + 3) >> 2), e = (ph + rw) & 3;
	u16 m0 = (u16)(0xFFFF << (4 * ph)), m1 = e ? (u16)(0xFFFF >> (4 * (4 - e))) : 0xFFFF;
	if (n == 1)
		m0 &= m1;
	vu16 *d = (vu16 *)VRAM_A + (zone_debut + (y + r0) * ZONE_LIGNE) / 2 + (x >> 2);
	src += 2 * n * r0;
	int r = r0;
	for (; r < rh; r++, d += ZONE_LIGNE / 2, src += 2 * n) {
		if (!salle_fenetre())
			break;
		const u16 *s = (const u16 *)src;
		d[0] = (u16)((d[0] & ~m0) | (s[0] & m0));
		for (int i = 1; i < n - 1; i++)
			d[i] = s[i];
		if (n > 1)
			d[n - 1] = (u16)((d[n - 1] & ~m1) | (s[n - 1] & m1));
	}
	return r;
}

// Palette déjà en banque F : écrite directement (16 mots), banque F rendue au processeur le temps de la copie seulement, E et G
// jamais touchées. glColorSubTableEXT de libnds coupait E, F et G jusqu'à 273 µs (4,3 lignes) : commencée à la ligne 211-214, elle
// finissait après 215, le moteur 3D dessinait le haut de l'image sans palette (lignes noires en haut pendant les fondus, vraie DS
// seulement : perf.txt d'Aru, 70 écritures finies après 214, dernière ligne 218).
// Création (1re fois, allocation par libnds) : pas après LIGNE_FIN_COPIES - LIGNES_LIBNDS.
#define LIGNES_LIBNDS 5   // création : 292 µs au plus / 63,6 µs par ligne = 4,6 (perf.txt du combat, vraie DS)
#define BANQUE_F_TAILLE 0x4000

bool salle_noir;
static bool fenetre_libnds(void) { u16 v = REG_VCOUNT; return salle_noir || (v >= 192 && v < LIGNE_FIN_COPIES - LIGNES_LIBNDS); }

bool salle_palette(int *nom, u32 *fmt, const u16 *c) {
	u32 o = *fmt * 16;   // GFX_PAL_FORMAT d'une texture 16 couleurs : adresse / 16 (banque F = palettes, emplacement 0)
	bool direct = *nom >= 0 && o + 32 <= BANQUE_F_TAILLE;
	if (!(direct ? salle_fenetre() : fenetre_libnds()))
		return false;
#if PERF
	u32 t0 = cpuGetTiming();
#endif
	if (direct) {
		u8 f = VRAM_F_CR;
		VRAM_F_CR = VRAM_ENABLE | VRAM_F_LCD;
		vu32 *d = (vu32 *)(VRAM_F + o / 2);
		const u16 *s = c;
		for (int i = 0; i < 8; i++, s += 2)
			d[i] = s[0] | (u32)s[1] << 16;
		VRAM_F_CR = f;
	} else if (*nom < 0) {
		int f = 0;
		glGenTextures(1, nom);
		glBindTexture(0, *nom);
		glColorTableEXT(0, 0, 16, 0, 0, c);
		glGetColorTableParameterEXT(0, GL_COLOR_TABLE_FORMAT_EXT, &f);
		*fmt = (u32)f;
	} else {
		glBindTexture(0, *nom);
		glColorSubTableEXT(0, 0, 16, 0, 0, c);
	}
#if PERF
	perf_vram(t0, true);
#endif
	return true;
}

static int envoi_fait;   // lignes déjà copiées de l'envoi en cours (copie reprise au retour vertical suivant)

void salle_vblank(void) {
	if (nb_a_supprimer) {
		glDeleteTextures(nb_a_supprimer, a_supprimer);
		nb_a_supprimer = 0;
	}
	while (nb_envoyees < nb_converties && salle_fenetre()) {
		const Envoi *v = &envois[nb_envoyees];
		Place *p = &cache[v->place];
		if (!envoi_fait && pal_nom[p->pal] < 0) {   // 1re texture du groupe avec cette palette : palette en VRAM
			u16 c[16];
			palettes_salle(p->pal, v->palette, c);   // palette animée ou décalage de couleur en cours (palettes.c)
			if (!salle_palette(&pal_nom[p->pal], &pal_fmt[p->pal], c))
				break;
		}
#if PERF
		u32 t0 = cpuGetTiming();
#endif
		u8 a = VRAM_A_CR, b = VRAM_B_CR;
		VRAM_A_CR = VRAM_ENABLE | VRAM_A_LCD;
		VRAM_B_CR = VRAM_ENABLE | VRAM_B_LCD;
		envoi_fait = copier_rect(p->x, p->y, p->rw, p->rh, passage + v->pixels, envoi_fait);
		VRAM_A_CR = a;
		VRAM_B_CR = b;
#if PERF
		perf_vram(t0, false);
#endif
		if (envoi_fait < p->rh)
			break;   // fenêtre passée : la suite au retour vertical suivant
		envoi_fait = 0;
		p->presente = 1;
		nb_envoyees++;
	}
}

int salle_nb_textures(void) {
	return nb_cache;
}

// Palettes du décor en VRAM refaites (palettes.c) : n palettes du jeu à partir de debut (en boucle sur les 256), toutes si tout, sinon
// celles marquées dans sales ; une écriture par palette, vue par toutes les textures qui la partagent. S'arrête à la ligne
// LIGNE_FIN_COPIES ; renvoie le nombre de palettes revues.
int salle_palettes_refaire(int debut, int n, bool tout, const u32 *sales) {
	int faits = 0;
	bool carte_ok = (int)rd8(0x060FDC51u) == cache_carte;   // sinon palettes animées : déjà celles de la carte suivante
	for (; faits < n; faits++) {
		int p = (debut + faits) % SALLE_PALETTES;
		if (pal_nom[p] < 0 || (!tout && (!carte_ok || !(sales[p >> 5] >> (p & 31) & 1))))
			continue;
		u16 c[16];
		palettes_salle(carte_ok ? p : -1, (const u16 *)tampon + pal_base[p], c);
		if (!salle_palette(&pal_nom[p], &pal_fmt[p], c))
			break;
	}
	return faits;
}

// ---- Cases des sprites dans la place libre de la zone (fil « Corriger le clignotement de Bilan ») ----
// Le budget mesuré range décor ET cases des personnages dans la même bande de
// 256 pixels. La zone a la taille du plus grand décor (1312 lignes) : dans une salle au décor plus petit (010_07 : 72 Ko), le reste
// accueille les cases, comme la VRAM VDP1 où les cases des personnages (0x48000..) suivent les textures de la carte.
// Une case reste à sa place jusqu'au prochain rangement de la zone (salle_zone_generation change).
bool salle_zone_case(int w, int h, u16 *x, u16 *y) {
	Place p = {0};
	p.rw = (u16)w;
	p.rh = (u16)h;
	if (!placer(&p))
		return false;
	*x = p.x;
	*y = p.y;
	return true;
}

u32 salle_zone_generation(void) {
	return zone_generation;
}

// Cases rendues (changement de salle, sprites_ram_oublier) : place libre = zone moins les textures du groupe.
void salle_zone_cases_vider(void) {
	if (nb_vides < 0) {
		vides_faire();
	} else {
		memcpy(libres, vides, sizeof(Rect) * nb_vides);
		nb_libres = nb_vides;
	}
	zone_generation++;
}

void salle_zone_cases_garder(const u16 (*r)[4], int n) {
	if (nb_vides < 0) {
		vides_faire();   // laisse la place libre dans libres
	} else {
		memcpy(libres, vides, sizeof(Rect) * nb_vides);
		nb_libres = nb_vides;
	}
	for (int i = 0; i < n; i++)
		occuper(r[i][0], r[i][1], r[i][2], r[i][3]);
}

// GFX_TEX_FORMAT d'un rectangle de la zone commençant à la ligne y, haut de h lignes (largeur 256, comme les textures du décor).
u32 salle_zone_format(int y, int h) {
	int ch = 0;
	while ((8 << ch) < h && ch < 7)
		ch++;
	return ((zone_debut + y * ZONE_LIGNE) >> 3) | (TEXTURE_SIZE_256 << 20) | (ch << 23) | (GL_RGB16 << 26)
	       | GL_TEXTURE_COLOR0_TRANSPARENT | TEXGEN_TEXCOORD;
}

// Copie d'un rectangle au retour vertical (lignes 192 à LIGNE_FIN_COPIES, comme salle_vblank) ; src : lignes de
// ((x & 3) + w + 3) / 4 mots de 16 bits, 1er pixel au pixel x & 3 du mot. Faux hors de la fenêtre : à refaire au suivant.
bool salle_zone_copier(int x, int y, int w, int h, const u8 *src, u16 *fait) {
	if (!salle_fenetre())
		return false;
#if PERF
	u32 t0 = cpuGetTiming();
#endif
	u8 a = VRAM_A_CR, b = VRAM_B_CR;
	VRAM_A_CR = VRAM_ENABLE | VRAM_A_LCD;
	VRAM_B_CR = VRAM_ENABLE | VRAM_B_LCD;
	*fait = (u16)copier_rect(x, y, w, h, src, *fait);
	VRAM_A_CR = a;
	VRAM_B_CR = b;
#if PERF
	perf_vram(t0, false);
#endif
	return *fait >= h;
}

// ---- Zone des effets (fil « Placer les effets dans la VRAM fixe ») ----
// Saturn : 0x58000-0x76FFF de la VRAM VDP1 (124 Ko) ne reçoit que les images d'effets : PROGRAM.007 résident, et les slots des
// modules de combat 500-504 (0x58000, 0x6A800, 0x70C00), sans allocateur. DS : les 448 lignes après le décor et les cases (56 Ko),
// réservées au démarrage avec la zone. Les 67 images de 007, même rognées, font 73,6 Ko :
// elles ne tiennent pas toutes à la fois. Rangées à la demande (sprites.c) en étagères : une étagère par hauteur, remplie de
// gauche à droite ; la zone est vidée quand une image ne tient plus ou quand les images d'un slot changent.
typedef struct { s16 y, h, x; } Etagere;
static Etagere etageres[SALLE_FX_PLACES];   // au plus une étagère par image rangée
static int nb_etageres, effets_bas;

void salle_zone_effets_vider(void) {
	nb_etageres = 0;
	effets_bas = cases_lignes;
}

bool salle_zone_effet(int w, int h, u16 *x, u16 *y) {
	int k = -1;
	for (int i = 0; i < nb_etageres; i++)   // étagère assez haute la plus basse, avec la place en largeur
		if (etageres[i].h >= h && etageres[i].x + w <= 256 && (k < 0 || etageres[i].h < etageres[k].h))
			k = i;
	if (k < 0) {
		if (w > 256 || effets_bas + h > zone_lignes || nb_etageres == SALLE_FX_PLACES)
			return false;
		k = nb_etageres++;
		etageres[k] = (Etagere){(s16)effets_bas, (s16)h, 0};
		effets_bas += h;
	}
	*x = (u16)etageres[k].x;
	*y = (u16)etageres[k].y;
	etageres[k].x += w;
	return true;
}

// Écran GAME OVER (images.c, gameover_afficher) : son image du haut est écrite directement en banque B, moitié haute de la zone
// (lignes 1024-2047). Les textures du décor gardées pour la carte sont marquées absentes : la reconstruction de la salle
// (salle_tampon_perdu, main.c) les renvoie. La Saturn recharge aussi sa VRAM VDP1 au redémarrage après la défaite.
void salle_zone_perdue(void) {
	for (int k = 0; k < nb_cache; k++)
		cache[k].presente = 0;
}
