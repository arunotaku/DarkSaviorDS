#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sprites.h"
#include "saturn_rt.h"
#include "rendu.h"
#include "palettes.h"
#include "salle.h"
#include "perf.h"

static void cases_vblank(void);   // cases des sprites en RAM (plus bas)
static u16 lut_joueur[16];        // table de couleurs VDP1 du joueur 0x05C79000 (plus bas)
static bool lut_joueur_ecrite;
static void sprites_lut_joueur_prendre(Sprites *s);
static void fx_vblank(void);      // images d'effets dans leur zone (plus bas)

// Fichiers de sprites chargés (Garian, ombre) : leurs palettes suivent le décalage de couleur (sprites_palettes_refaire).
#define CHARGES_MAX 4
static Sprites *charges[CHARGES_MAX];

// Fichier DSS1 (outils/extraction/export_sprites.py) : en-tête (8 + 32), descripteurs (16 par image), pixels, séquences, u32 final
// = début des séquences. En RAM : en-tête + descripteurs, puis tout ce qui suit les pixels.
bool sprites_charger(Sprites *s, const char *chemin) {
	memset(s, 0, sizeof(*s));
	s->courante = -1;
	s->demandee = -1;
	s->pal_nom = -1;
	FILE *f = fopen(chemin, "rb");
	if (!f)
		return false;
	u8 entete[8];
	u32 off_seq = 0;
	fseek(f, 0, SEEK_END);
	long taille = ftell(f);
	if (taille < 44 || fseek(f, taille - 4, SEEK_SET) || fread(&off_seq, 4, 1, f) != 1 || fseek(f, 0, SEEK_SET)
	    || fread(entete, 1, 8, f) != 8 || memcmp(entete, "DSS1", 4) != 0) {
		fclose(f);
		return false;
	}
	u32 tete = 8 + 32 + 16 * *(u16 *)(entete + 4), queue = taille - off_seq;
	s->donnees = malloc(tete + queue);
	if (!s->donnees || off_seq < tete || fseek(f, 0, SEEK_SET) || fread(s->donnees, 1, tete, f) != tete
	    || fseek(f, off_seq, SEEK_SET) || fread(s->donnees + tete, 1, queue, f) != queue) {
		fclose(f);
		sprites_liberer(s);
		return false;
	}
	s->fichier = f;
	s->decalage = off_seq - tete;
	s->nb = *(u16 *)(s->donnees + 4);
	s->palette = (const u16 *)(s->donnees + 8);
	memcpy(s->couleurs, s->palette, sizeof(s->couleurs));
	s->images = (const DssImage *)(s->donnees + 8 + 32);
	s->nb_sequences = *(u16 *)(s->donnees + 6);
	s->sequences = s->nb_sequences ? (const DssSequence *)(s->donnees + tete) : NULL;
	// case fixe : plus grande image du fichier + 1 colonne et 1 ligne transparentes (la DS lit le texel u = largeur au bord du
	// panneau), comme les cases des PNJ ; garian.dss : 88 x 90 -> 89 x 91
	int lmax = 0, hmax = 0;
	for (int i = 0; i < s->nb; i++) {
		if (s->images[i].largeur > lmax) lmax = s->images[i].largeur;
		if (s->images[i].hauteur > hmax) hmax = s->images[i].hauteur;
	}
	s->a_case = lmax > 0 && salle_zone_fixe(lmax + 1, hmax + 1, &s->cx, &s->cy);
	for (int i = 0; i < CHARGES_MAX; i++)
		if (!charges[i]) {
			charges[i] = s;
			break;
		}
	return true;
}

void sprites_liberer(Sprites *s) {
	for (int i = 0; i < CHARGES_MAX; i++)
		if (charges[i] == s)
			charges[i] = NULL;
	free(s->pixels);
	if (s->pal_nom >= 0)
		glDeleteTextures(1, &s->pal_nom);
	free(s->donnees);
	if (s->fichier)
		fclose(s->fichier);
	memset(s, 0, sizeof(*s));   // la case fixe reste à Garian dans la zone (salle_zone_fixe la redonne au même)
	s->courante = -1;
	s->demandee = -1;
	s->pal_nom = -1;
}

// Copies au retour vertical : écrire dans la VRAM des textures ou des palettes pendant l'affichage fait dessiner à la vraie DS
// des lignes sans texture (lignes noires de l'écran du haut, que melonDS ne montre pas). Une image demandée pendant l'image est
// donc recopiée dans sa place par sprites_vblank (main.c, juste après swiWaitForVBlank, avant que le moteur 3D ne commence
// l'image suivante) et n'est utilisable qu'à l'image suivante. Plus aucune texture libnds : tout est dans la zone (salle.c).
void sprites_vblank(void) {
	// cases fixes (Garian) : palette créée la 1re fois, puis image demandée recopiée dans la case, comme 0x48000 sur Saturn
	for (int i = 0; i < CHARGES_MAX; i++) {
		Sprites *s = charges[i];
		if (!s || !s->a_case)
			continue;
		if (s->pal_nom < 0) {
			u16 p[16];
			palettes_decaler(s->couleurs, p);   // décalage de couleur en cours (palettes.c)
			if (!salle_palette(&s->pal_nom, &s->pal_fmt, p))
				break;
			s->pal_a_refaire = false;
		} else if (s->pal_a_refaire) {   // table du joueur changée (flash du sol) : même retour vertical que l'image
			u16 p[16];
			palettes_decaler(s->couleurs, p);
			if (!salle_palette(&s->pal_nom, &s->pal_fmt, p))
				break;
			s->pal_a_refaire = false;
		}
		if (!s->pixels)
			continue;
		const DssImage *im = &s->images[s->demandee];
		if (!salle_zone_copier(s->cx, s->cy, im->largeur + 1, im->hauteur + 1, (const u8 *)s->pixels, &s->fait))
			break;   // fenêtre de copie passée : au prochain retour vertical
		free(s->pixels);
		s->pixels = NULL;
		s->courante = s->demandee;
		s->demandee = -1;
	}
	cases_vblank();   // images des PNJ et du compagnon dans leur case de la zone (fenêtre de copie de salle.c)
	fx_vblank();      // images d'effets dans la zone des effets (salle.c)
}

// Demande l'image n : pixels lus dans le fichier et mis en lignes de mots de 16 bits commençant au pixel cx & 3
// (salle_zone_copier), avec une colonne et une ligne transparentes en plus ; recopiés dans la case au prochain retour vertical.
static void demander(Sprites *s, int n) {
	const DssImage *im = &s->images[n];
	u8 *src = malloc(im->octets);
	if (!src)
		return;
	if (fseek(s->fichier, im->off_pixels, SEEK_SET) || fread(src, 1, im->octets, s->fichier) != im->octets) {
		free(src);
		return;
	}
	int l = im->largeur, h = im->hauteur, ph = s->cx & 3, m = (ph + l + 1 + 3) >> 2;
	u16 *buf = calloc((size_t)(m * (h + 1)), 2);
	if (buf) {
		for (int y = 0; y < h; y++) {
			const u8 *p = src + y * l / 2;
			u16 *d = buf + y * m;
			for (int i = 0; i < l; i++) {
				int q = ph + i;
				d[q >> 2] |= (u16)(((p[i >> 1] >> ((i & 1) * 4)) & 15) << (4 * (q & 3)));
			}
		}
		free(s->pixels);
		s->pixels = buf;
		s->fait = 0;
		s->demandee = n;
	}
	free(src);
}

// Image n de la case fixe du fichier (Garian) : celle qui sera dans la case au prochain retour vertical, quand la scène s'affiche.
bool sprites_tex(Sprites *s, int n, SpriteTex *t) {
	if (n < 0 || n >= s->nb || s->images[n].largeur == 0)
		return false;
	if (!s->a_case)
		return false;
	sprites_lut_joueur_prendre(s);
	if (n == s->courante && s->pixels) {   // revenu à l'image de la case avant la copie de la suivante : copie annulée
		free(s->pixels);
		s->pixels = NULL;
		s->demandee = -1;
	}
	if (n != s->courante && (n != s->demandee || !s->pixels))
		demander(s, n);
	// Dessinée au prochain retour vertical, celui où sprites_vblank recopie l'image demandée dans la case : taille de l'image
	// demandée (comme le VDP1, qui dessine chaque image avec sa commande).
	int k = s->pixels ? s->demandee : s->courante;
	if (k < 0 || s->pal_nom < 0)
		return false;
	const DssImage *im = &s->images[k];
	t->fmt = salle_zone_format(s->cy, im->hauteur + 1);
	t->pal = s->pal_fmt;
	t->du = s->cx * 16;
	t->w = im->largeur;
	t->h = im->hauteur;
	return true;
}

// ---- Sprites lus dans la RAM Saturn (PNJ, compagnon) ----
// Objet sprite (+9 bit 0x08) : +0x60 base du fichier de sprites (fichier + 8, 0x060182A4), +0x64 entrée de l'image
// courante (base + 4 + 12 x image, écrite par l'animation 0x06011230), +0x24 couleur VDP1 (palette copiée par 0x060182A4
// en 0x060FE7D4 + 8 x (couleur - 0xF200)), +0x69 sens. Entrée de 12 octets (format de outils/extraction/export_sprites.py) :
// w0 pixels en base + 4 x w0, w1 bit 15 = compressé et descripteur en base + (w1 & 0x7FFF), w3 taille VDP1, w4 octets.
#define RAM_DEBUT 0x06000000u
#define RAM_FIN   0x06100000u
#define PALETTES_OBJETS 0x060FE7D4u
// Cases fixes, comme le VDP1 (fil « Corriger le clignotement de Bilan ») : la Saturn donne à chaque objet une case
// fixe en VRAM VDP1 (0x06017F88 à l'entrée de salle ; Bilan : 0x4ED40 dans le dump BILAN SAT) et y recopie son image courante
// (0x06011500). Avant : une texture libnds par image (puissance de 2, 4 à 16 Ko pour Bilan), gardées par 16 : la VRAM des sprites
// se remplissait (8 Ko libres mesurés en combat) et les images suivantes étaient refusées (Bilan clignotait).
// Ici : une case par objet dans la place libre de la zone décor (salle_zone_case), de la taille de la plus grande image de son
// fichier + 1 colonne et 1 ligne transparentes (la DS lit le texel de la coordonnée u = largeur au bord de la commande).
// 18 cases : 16 cases de PNJ au plus dans une salle (056_07, 011_06 : extrait/mesure_zones.txt) + le compagnon + Garian quand
// il a le fichier d'un autre objet (main.c GARIAN_FICHIER, dump GARIANIMPLORE).
#define CASES_MAX 18
// Plus grande image décompressée dans pixels_ram, mesurée hors DS (docs/ram.md) : flux FX complet
// de PROGRAM.500/501 (descripteur 0x2696A4 / 0x268100, 25 616 octets ; fx_pixels décompresse jusqu'à la fin de l'image) ;
// sprites du disque 8 892 (PROGRAM.169), table FX 0x06029C1C 3 296, roses 497 744.
#define PIXELS_MAX 25616

typedef struct {
	u32 objet, base;          // 0 = libre ; base : fichier de sprites de l'objet (+0x60)
	u32 generation;           // rangement de la zone où la case a été prise (salle_zone_generation)
	u16 x, y;                 // coin de la case dans la zone (pixel, ligne)
	u16 cw, ch;               // taille de la case (plus grande image du fichier + 1), gardée si l'objet change de fichier
	// image dans la case (affichée) : ent 0 = rien encore
	u32 ent;
	u16 w3;
	s16 dx, bas;
	u32 fmt;                  // GFX_TEX_FORMAT de la case, hauteur de l'image affichée + 1
	u16 couleurs[16];         // palette de l'image affichée, sans décalage (lue quand l'image a été demandée)
	// image demandée, copiée au prochain retour vertical
	u32 ent_dem;
	u16 w3_dem;
	s16 dx_dem, bas_dem;
	u16 pl, ph, pl_dem, ph_dem;   // taille du rectangle du descripteur (x1 - x0, y1 - y0), égale à l'image sauf image étirée
	u16 couleurs_dem[16];
	u8 *pixels;               // NULL : rien à copier
	u16 fait;                 // lignes déjà copiées
	u32 vu;                   // image rendue (image_n) où l'objet a été dessiné pour la dernière fois
	// Case déplacée (fichier plus grand, case_de) : l'image affichée (ent, w3, fmt... d'avant) reste à l'ancienne place, colonne
	// ax, et sert jusqu'à la copie de la 1re image à la nouvelle place. aref = zone_refaite + 1 au déplacement, 0 : rien.
	u16 ax, aref;
} CaseRam;

static CaseRam cases[CASES_MAX];
static int case_pal_nom[CASES_MAX] = { [0 ... CASES_MAX - 1] = -1 };   // palette de la case : nom GL sans image (banque F)
static u32 case_pal_fmt[CASES_MAX];
static u8 pixels_ram[PIXELS_MAX];
static int nb_dessines, nb_echecs;   // compteurs de l'image en cours (diagnostic)
static u32 image_n;                  // images rendues (sprites_ram_image)
static u16 zone_refaite;             // place libre refaite depuis les cases (case_evincer) : une ancienne place peut être reprise

static bool dans_ram(u32 a, u32 n) { return a >= RAM_DEBUT && a + n <= RAM_FIN; }

// LZSS des sprites (routine 0x0601B870, comme outils/commun/lzss_sat.py) : drapeaux bit faible d'abord, 1 = littéral,
// 0 = [b0][b1] distance ((b1 >> 4) << 8) | b0 (0 = fin), longueur (b1 & 15) + 3. Renvoie le nombre d'octets produits.
static int lzss_ram(u32 src, u8 *dst, int max) {
	// lecture directe dans la RAM haute (octets dans l'ordre Saturn) : rd8 par octet coûtait l'essentiel du rendu des acteurs
	// d'un seul tenant jusqu'à la fin de la RAM haute ou la 1re page prêtée (saturn_rt.h ; code SH-2, jamais des images : le flux
	// s'arrêterait là, image refusée plutôt que lue de travers)
	const ram8 *p = saturn_bloc(src, 1);   // rangement : saturn_ram.h (OPTI_RAM_MOTS)
	if (!p)
		return 0;
	u32 lg = RAM_FIN - src;
	if (lg > 2 * PIXELS_MAX)
		lg = 2 * PIXELS_MAX;   // garde-fou si le flux est faux
	for (u32 o = ((src | 0xFFFu) + 1) - src; o < lg; o += 0x1000)
		if (saturn_pretee(src + o)) {
			lg = o;
			break;
		}
	const ram8 *fin = p + lg;
	int n = 0;
	while (n < max && p < fin) {
		u32 drapeaux = RAM_O8_SUIV(p);
		for (int k = 0; k < 8 && n < max; k++, drapeaux >>= 1) {
			if (drapeaux & 1) {
				if (p >= fin)
					return n;
				dst[n++] = RAM_O8_SUIV(p);
				continue;
			}
			if (p + 2 > fin)
				return n;
			u32 b0 = RAM_O8(p), b1 = RAM_O8(p + 1);
			p += 2;
			int dist = ((b1 >> 4) << 8) | b0;
			if (dist == 0 || dist > n)
				return n;
			for (int l = (b1 & 15) + 3; l > 0 && n < max; l--, n++)
				dst[n] = dst[n - dist];
		}
	}
	return n;
}

// Décode l'image (entrée `ent`, fichier de base `base`) dans pixels_ram (format DS : pixel gauche dans les bits bas, 15 -> 0) ;
// faux si les données ne sont pas valides.
static bool image_ram(u32 base, u32 ent) {
	u32 w0 = rd16s(ent) & 0xFFFF, w1 = rd16s(ent + 2) & 0xFFFF, w3 = rd16s(ent + 6) & 0xFFFF, w4 = rd16s(ent + 8) & 0xFFFF;
	int largeur = (w3 >> 8) * 8, hauteur = w3 & 0xFF;
#if PERF
	if (largeur && (int)w4 == largeur * hauteur / 2 && w4 > perf_pixels_max)
		perf_pixels_max = w4;   // audit RAM : mesure de PIXELS_MAX
#endif
	if (largeur == 0 || hauteur == 0 || (int)w4 != largeur * hauteur / 2 || (int)w4 > PIXELS_MAX || !dans_ram(base + 4 * w0, 1))
		return false;
	if (w1 & 0x8000) {
		if (lzss_ram(base + 4 * w0, pixels_ram, w4) != (int)w4)
			return false;
	} else {
		const ram8 *s = dans_ram(base + 4 * w0, w4) ? saturn_bloc(base + 4 * w0, w4) : NULL;   // NULL : page prêtée (saturn_rt.h)
		if (!s)
			return false;
#if OPTI_RAM_MOTS
		ram_vers_octets(pixels_ram, s, w4);   // F3b : octets dans l'ordre Saturn
#else
		memcpy(pixels_ram, s, w4);
#endif
	}
	// la Saturn met le pixel de gauche dans les 4 bits hauts, la DS dans les bas ; l'indice 15 est le code de fin du VDP1
	// (jamais dessiné, comme l'indice 0) : il devient 0, seul indice transparent de la DS (voir export_sprites.py)
	for (u32 i = 0; i < w4; i++) {
		u32 p = pixels_ram[i], g = p >> 4, d = p & 15;
		pixels_ram[i] = (g == 15 ? 0 : g) | ((d == 15 ? 0 : d) << 4);
	}
	return true;
}

// Plus grande image du fichier : table à base + 4, entrées de 12 octets, jusqu'au premier descripteur (base + (w1 & 0x7FFF)).
// Images compressées ou non (w1 bit 15) : le marin de 010_00 (0x0608E794, dump PONT DU BATEAU) a 2 images non compressées ;
// la table s'arrête exactement au 1er descripteur pour les 3 objets de ce dump.
static bool fichier_max(u32 base, int *lmax, int *hmax) {
	u32 fin = RAM_FIN;
	*lmax = *hmax = 0;
	for (u32 o = base + 4; o + 12 <= fin && dans_ram(o, 12); o += 12) {
		u32 w1 = rd16s(o + 2) & 0xFFFF, w3 = rd16s(o + 6) & 0xFFFF;
		if (w3 == 0)
			break;
		if (base + (w1 & 0x7FFF) < fin)
			fin = base + (w1 & 0x7FFF);
		int l = (w3 >> 8) * 8, h = w3 & 0xFF;
		if ((int)(rd16s(o + 8) & 0xFFFF) != l * h / 2)
			continue;   // pas une image (même test qu'image_ram) : types 22, 24, 26 (PROGRAM.130/132/134, 1024 x 28 lu)
		if (l > *lmax) *lmax = l;
		if (h > *hmax) *hmax = h;
	}
	return *lmax > 0;
}

static void case_liberer(CaseRam *c) {
	free(c->pixels);
	c->pixels = NULL;
	c->objet = 0;
	c->ent = c->ent_dem = 0;
	c->aref = 0;
}

// Table de couleurs VDP1 du joueur (couleur 0xF200, VRAM VDP1 0x79000, 16 couleurs) [vérifié : désassemblage 0x0600EA0A, 0x0600D7CE,
// 0x060182A4]. Les PNJ ont leur palette dans le miroir 0x060FE7D4 (0x060182A4), recopié en VRAM VDP1 par 0x0600D7CE.
// Le combattant joué (Garian au retour du combat, monstre capturé au début) reçoit la sienne de 0x0600EA0A, écrite directement en
// VRAM VDP1 : le miroir garde celle de Garian. Ici : les 32 octets écrits en 0x05C79000 (saturn_rt.h), lus pour le joueur à la
// place du miroir. 0x0600EA0A lit aussi un autre fichier à la même adresse (+0x60 inchangé) : la case du joueur est rendue.
#define OBJET_JOUEUR 0x060DEF00u
// La même table colore Garian (PROGRAM.108, garian.dss : commande VDP1 couleur 0xF200, dump GARIANROSE) : le flash du sol
// 0x0601BE4C la remplit d'une couleur pour une image de logique (docs/sprites.md §6), garian.dss suit donc la table (`prendre`).
void sprites_lut_joueur_ecrire(uint32_t a, uint32_t v, int taille) {
	u32 o = ((a & 0x0FFFFFFFu) - 0x05C79000u) >> 1;
	u16 avant[2] = { lut_joueur[o], o + 1 < 16 ? lut_joueur[o + 1] : 0 };
	if (taille == 4 && o + 1 < 16) {
		lut_joueur[o] = (u16)(v >> 16);
		lut_joueur[o + 1] = (u16)v;
	} else if (taille == 2) {
		lut_joueur[o] = (u16)v;
	} else {
		return;
	}
	lut_joueur_ecrite = true;
	if (avant[0] == lut_joueur[o] && (taille != 4 || avant[1] == lut_joueur[o + 1]))
		return;   // rien de changé (0x0600D7CE recopie le miroir à chaque entrée de salle)
	for (int i = 0; i < CASES_MAX; i++)
		if (cases[i].objet == OBJET_JOUEUR)
			case_liberer(&cases[i]);
}

uint32_t sprites_lut_joueur_lire(uint32_t a, int taille) {
	u32 o = ((a & 0x0FFFFFFFu) - 0x05C79000u) >> 1;
	if (taille == 4 && o + 1 < 16)
		return (u32)lut_joueur[o] << 16 | lut_joueur[o + 1];
	if (taille == 2)
		return lut_joueur[o];
	return taille == 1 ? (a & 1 ? lut_joueur[o] & 0xFF : lut_joueur[o] >> 8) : 0;
}

// Garian (garian.dss) : couleurs de la table au moment du dessin ; changées, palette réécrite au retour vertical suivant, celui où
// l'image de ce dessin est recopiée dans sa case (sprites_vblank).
static void sprites_lut_joueur_prendre(Sprites *s) {
	if (!lut_joueur_ecrite || !memcmp(s->couleurs, lut_joueur, sizeof(s->couleurs)))
		return;
	memcpy(s->couleurs, lut_joueur, sizeof(s->couleurs));
	s->pal_a_refaire = true;
}

// Plus de place pour une case w x h. Saturn : chaque objet a sa case fixe, rendue à l'entrée de salle (0x06017F88). Ici les
// cases se prennent au 1er dessin et ne se rendaient qu'au changement de salle : les objets sortis de l'écran ou cachés
// (cadavres de 048_07 avant et après la scène du slime) gardaient la leur, et le dernier objet à entrer à l'écran n'en trouvait
// plus (sprite absent). Une case dont l'objet n'a pas été dessiné depuis 2 images rendues est rendue : sa place est reprise
// si elle convient, sinon toutes celles-là sont rendues et la place libre refaite. Le sprite revient avec une image de retard
// (copie au retour vertical, `!c->ent` de sprites_ram_tex). NULL : rien à rendre ou toujours pas de place.
static CaseRam *case_evincer(int w, int h) {
	CaseRam *meilleure = NULL;
	for (int i = 0; i < CASES_MAX; i++) {
		CaseRam *c = &cases[i];
		if (c->objet && image_n - c->vu >= 2 && c->cw >= w && c->ch >= h
		    && (!meilleure || c->cw * c->ch < meilleure->cw * meilleure->ch))
			meilleure = c;
	}
	if (meilleure) {
		u16 x = meilleure->x, y = meilleure->y, cw = meilleure->cw, ch = meilleure->ch;
		case_liberer(meilleure);
		meilleure->x = x;
		meilleure->y = y;
		meilleure->cw = cw;
		meilleure->ch = ch;
		return meilleure;
	}
	bool une = false;
	for (int i = 0; i < CASES_MAX; i++)
		if (cases[i].objet && image_n - cases[i].vu >= 2) {
			case_liberer(&cases[i]);
			une = true;
		}
	if (!une)
		return NULL;
	zone_refaite++;   // anciennes places des cases déplacées rendues à la zone
	u16 r[CASES_MAX][4];
	int n = 0;
	CaseRam *libre = NULL;
	for (int i = 0; i < CASES_MAX; i++) {
		const CaseRam *c = &cases[i];
		if (!c->objet) {
			if (!libre)
				libre = &cases[i];
			continue;
		}
		r[n][0] = c->x; r[n][1] = c->y; r[n][2] = c->cw; r[n][3] = c->ch;
		n++;
	}
	salle_zone_cases_garder(r, n);
	if (!libre || !salle_zone_case(w, h, &libre->x, &libre->y))
		return NULL;
	libre->cw = (u16)w;
	libre->ch = (u16)h;
	return libre;
}

// Case de l'objet : trouvée, ou prise dans la place libre de la zone ; NULL si plus de case ou plus de place.
static CaseRam *case_de(u32 objet, u32 base) {
	u32 g = salle_zone_generation();
	CaseRam *libre = NULL;
	int l, h;
	for (int i = 0; i < CASES_MAX; i++) {
		CaseRam *c = &cases[i];
		if (c->objet && c->generation != g)
			case_liberer(c);   // zone rangée de nouveau : la case est perdue
		if (c->objet == objet) {
			// Autre fichier de sprites (apparence copiée d'un autre objet : Lance <-> Bilan en 037_01) : la case garde
			// sa place, comme la case VDP1 de l'objet où la Saturn recopie chaque image ; agrandie seulement si la plus grande
			// image du nouveau fichier n'y tient pas. Avant, la case était lâchée sans rendre sa place à la zone (rien ne la rend
			// avant le changement de salle) : chaque échange du clignotement en prenait une neuve (73 x 80 puis 113 x 108), la zone
			// se remplissait et l'objet n'était plus dessiné.
			if (c->base != base) {
				u16 x = c->x, y = c->y;
				if (!fichier_max(base, &l, &h)
				    || ((l + 1 > c->cw || h + 1 > c->ch) && !salle_zone_case(l + 1, h + 1, &x, &y)))
					return NULL;
				// Place gardée : l'image déjà copiée reste dans la case et peut être dessinée tant que la nouvelle n'est pas
				// copiée (c->ent gardé : une case jamais servie n'est pas dessinée, sprites_ram_tex). Nouvelle place : rien
				// de copié.
				if (x != c->x || y != c->y) {
					c->ax = c->x;   // image affichée gardée à l'ancienne place (sprites_ram_tex)
					c->aref = c->ent ? (u16)(zone_refaite + 1) : 0;
					c->x = x;
					c->y = y;
					c->cw = (u16)(l + 1);
					c->ch = (u16)(h + 1);
					c->ent = 0;
				}
				free(c->pixels);
				c->pixels = NULL;
				c->ent_dem = 0;
				c->base = base;
			}
			return c;
		}
		if (!c->objet && !libre)
			libre = c;
	}
	if (!fichier_max(base, &l, &h))
		return NULL;
	u16 cw = (u16)(l + 1), ch = (u16)(h + 1);
	if (!libre || !salle_zone_case(cw, ch, &libre->x, &libre->y)) {
		libre = case_evincer(cw, ch);
		if (!libre)
			return NULL;
		cw = libre->cw;
		ch = libre->ch;
	}
	libre->objet = objet;
	libre->base = base;
	libre->generation = g;
	libre->cw = cw;
	libre->ch = ch;
	libre->ent = libre->ent_dem = 0;
	return libre;
}

// Image demandée : pixels mis dans des lignes de mots de 16 bits commençant au pixel x & 3 (salle_zone_copier), avec une
// colonne et une ligne transparentes en plus à droite et en bas.
static bool case_demander(CaseRam *c, u32 base, u32 ent, u32 pal, u32 desc) {
	if (!image_ram(base, ent))
		return false;
	u32 w3 = rd16s(ent + 6) & 0xFFFF;
	int l = (w3 >> 8) * 8, h = w3 & 0xFF, ph = c->x & 3, n = (ph + l + 1 + 3) >> 2;
	u16 *buf = calloc((size_t)(n * (h + 1)), 2);
	if (!buf)
		return false;
	for (int y = 0; y < h; y++) {
		const u8 *s = pixels_ram + y * l / 2;
		u16 *d = buf + y * n;
		for (int i = 0; i < l; i++) {
			int q = ph + i;
			d[q >> 2] |= (u16)(((s[i >> 1] >> ((i & 1) * 4)) & 15) << (4 * (q & 3)));
		}
	}
	free(c->pixels);
	c->pixels = (u8 *)buf;
	c->fait = 0;
	c->ent_dem = ent;
	c->w3_dem = (u16)w3;
	c->dx_dem = (s16)rd16s(desc);
	c->bas_dem = (s16)rd16s(desc + 6);
	c->pl_dem = (u16)(rd16s(desc + 2) - rd16s(desc));
	c->ph_dem = (u16)(rd16s(desc + 6) - rd16s(desc + 4));
	if (c->pl_dem == 0 || c->pl_dem > 512 || c->ph_dem == 0 || c->ph_dem > 512) {   // descripteur incohérent : taille de l'image
		c->pl_dem = (u16)l;
		c->ph_dem = (u16)h;
	}
	// palette lue maintenant : au fondu de porte, la salle suivante peut déjà avoir réécrit 0x060FE7D4 (docs/sprites.md)
	for (int i = 0; i < 16; i++)
		c->couleurs_dem[i] = (pal ? rd16s(pal + 2 * i) : lut_joueur[i]) & 0x7FFF;   // pal 0 : table du joueur
	return true;
}

bool sprites_ram_tex(u32 objet, SpriteTex *t) {
	u32 base = rd32(objet + 0x60), ent = rd32(objet + 0x64);
	u32 couleur = rd16s(objet + 0x24) & 0xFFFF;
	u32 pal = PALETTES_OBJETS + 8 * (couleur - 0xF200);
	u32 desc = base + (rd16s(ent + 2) & 0x7FFF);
	if (!dans_ram(base, 16) || !dans_ram(ent, 12) || !dans_ram(pal, 32) || !dans_ram(desc, 8)) {
		nb_echecs++;
		return false;
	}
	if (objet == OBJET_JOUEUR && couleur == 0xF200 && lut_joueur_ecrite)
		pal = 0;   // joueur : table écrite en VRAM VDP1 par 0x0600EA0A, pas le miroir (sprites_lut_joueur_ecrire)
	CaseRam *c = case_de(objet, base);
	if (!c) {   // plus de case libre ou plus de place dans la zone
		nb_echecs++;
		return false;
	}
	c->vu = image_n;
	if (ent == c->ent && c->pixels) {   // revenu à l'image affichée avant la copie de la suivante : copie annulée
		free(c->pixels);
		c->pixels = NULL;
	}
	if (ent != c->ent && (ent != c->ent_dem || !c->pixels) && !case_demander(c, base, ent, pal, desc)) {
		nb_echecs++;
		return false;
	}
	// La commande dessinée ici s'affiche à partir du prochain retour vertical (glFlush), là où cases_vblank copie l'image demandée
	// dans la case : il prend donc les dimensions de l'image demandée. Avec celles de l'image encore dans la case, chaque nouvelle
	// image était montrée dans le panneau de la précédente (rogné, décalé) : étapes d'animation fausses (oiseaux, Drizzit).
	// Comme le VDP1, qui dessine chaque image avec la taille de la commande de la même image.
	// Case jamais servie (objet entré, case neuve ou déplacée) : pas dessinée avant que sa 1re image ne soit copiée. Dessinée tout
	// de suite, elle montrait ce que la zone avait à cette place avec la palette laissée par l'objet précédent de la case (noire
	// à la fin d'un fondu de fermeture), si la copie ne finissait pas au retour vertical suivant : compagnon en morceaux et PNJ
	// noirs à l'ouverture du fondu. Une image de logique de retard à l'apparition, cachée par le noir à l'entrée de salle.
	// Case déplacée (fichier plus grand : Lance qui se change en Bilan, Mine 037_01_p1 / _p3, PROGRAM.198 73 x 80 -> PROGRAM.126
	// 113 x 108) : image d'avant dessinée à son ancienne place jusqu'à la copie de la nouvelle, au lieu d'une image sans l'objet.
	bool ancienne = !c->ent && c->aref && c->aref == (u16)(zone_refaite + 1);
	if (!c->ent && !ancienne)
		return false;
	bool dem = c->pixels != NULL && !ancienne;
	u16 w3 = dem ? c->w3_dem : c->w3;
	t->fmt = dem ? salle_zone_format(c->y, (w3 & 0xFF) + 1) : c->fmt;
	t->pal = case_pal_fmt[c - cases];
	t->du = (ancienne ? c->ax : c->x) * 16;
	t->w = (w3 >> 8) * 8;
	t->h = w3 & 0xFF;
	nb_dessines++;
	return true;
}

bool sprites_ram_pas_servie(u32 objet) {
	for (int i = 0; i < CASES_MAX; i++)
		if (cases[i].objet == objet)
			return !cases[i].ent;
	return false;
}

// Retour vertical : images demandées copiées dans leur case, puis palette de la case (sprites_vblank).
static void cases_vblank(void) {
	u32 g = salle_zone_generation();
	for (int i = 0; i < CASES_MAX; i++) {
		CaseRam *c = &cases[i];
		if (!c->objet || !c->pixels)
			continue;
		if (c->generation != g) {   // zone rangée de nouveau : ne pas écrire sur les textures du décor
			case_liberer(c);
			continue;
		}
		int l = (c->w3_dem >> 8) * 8, h = c->w3_dem & 0xFF;
		if (!salle_zone_copier(c->x, c->y, l + 1, h + 1, c->pixels, &c->fait) || !salle_fenetre())
			return;   // fenêtre passée (copie ou palette) : la suite au prochain retour vertical
		// Palette refusée : image gardée comme demandée (copie finie, rien à recopier), palette refaite au retour vertical suivant.
		// Avant le refus était ignoré : une 1re création de palette (libnds, avant la ligne 210 seulement, salle.c)
		// après une copie finie aux lignes 210-213 laissait la case sans palette (GFX_PAL_FORMAT 0 = 1re palette de la banque F)
		// jusqu'à l'image suivante de l'objet : marin de 021_05 rayé jaune et vert en partie neuve, normal dès qu'il se tourne.
		u16 p[16];
		palettes_decaler(c->couleurs_dem, p);   // décalage de couleur en cours (palettes.c)
		if (!salle_palette(&case_pal_nom[i], &case_pal_fmt[i], p))   // 1re fois créée en banque F, réécrite ensuite
			return;
		free(c->pixels);
		c->pixels = NULL;
		c->ent = c->ent_dem;
		c->aref = 0;
		c->w3 = c->w3_dem;
		c->dx = c->dx_dem;
		c->bas = c->bas_dem;
		c->pl = c->pl_dem;
		c->ph = c->ph_dem;
		c->fmt = salle_zone_format(c->y, h + 1);
		memcpy(c->couleurs, c->couleurs_dem, sizeof(c->couleurs));
	}
}

void sprites_ram_compteurs(int *dessines, int *echecs) {
	*dessines = nb_dessines;
	*echecs = nb_echecs;
	nb_dessines = nb_echecs = 0;
}

// Début d'une image rendue (dessiner_scene) : repère des cases dont l'objet n'est plus dessiné (case_evincer).
void sprites_ram_image(void) {
	image_n++;
}

// Changement de salle : cases rendues à la zone (la Saturn les redonne à l'entrée de salle, 0x06017F88).
void sprites_ram_oublier(void) {
	for (int i = 0; i < CASES_MAX; i++)
		case_liberer(&cases[i]);
	salle_zone_cases_vider();
}

void animation_lancer(Animation *a, int sequence) {
	a->sequence = sequence;
	a->pas = 0;
	a->tick = 0;
	a->finie = false;
}

int animation_avancer(const Sprites *s, Animation *a, int incr) {
	if (!s->sequences || a->sequence < 0 || a->sequence >= s->nb_sequences)
		return 0;
	const DssSequence *q = &s->sequences[a->sequence];
	if (q->nb_pas == 0)
		return 0;
	const u8 *pas = s->donnees + q->off_pas - s->decalage;
	int frame = pas[a->pas * 2];
	int duree = pas[a->pas * 2 + 1];
	a->tick += incr;
	if (duree != 127 && a->tick >= duree && !a->finie) {
		a->tick = 0;
		if (a->pas + 1 < q->nb_pas)
			a->pas++;
		else if (q->boucle)
			a->pas = 0;
		else
			a->finie = true;
	}
	return frame;
}

// Décalage de couleur changé (palettes.c) : palettes des images en VRAM refaites (fichiers chargés, cache des sprites en RAM).
// Les images pas encore copiées la prennent à leur copie (sprites_vblank).
static bool fx_palettes_refaire(void);   // plus bas, avec la zone des effets
bool sprites_palettes_refaire(void) {
	u16 p[16];
	for (int i = 0; i < CHARGES_MAX; i++) {
		Sprites *s = charges[i];
		if (!s)
			continue;
		if (s->pal_nom < 0)
			continue;   // palette pas encore créée : elle prendra le décalage en cours (sprites_vblank)
		palettes_decaler(s->couleurs, p);
		if (!salle_palette(&s->pal_nom, &s->pal_fmt, p))
			return false;
	}
	for (int i = 0; i < CASES_MAX; i++) {
		// palette de l'image affichée, lue quand elle a été demandée : au fondu de porte, la salle suivante a déjà réécrit la palette
		// en RAM (0x060182A4) alors que l'image gelée montre encore l'ancienne (sur Saturn, le VDP1 garde l'image déjà dessinée)
		if (!cases[i].objet || !cases[i].ent || case_pal_nom[i] < 0)
			continue;
		palettes_decaler(cases[i].couleurs, p);
		if (!salle_palette(&case_pal_nom[i], &case_pal_fmt[i], p))
			return false;
	}
	return fx_palettes_refaire();
}

// ---- FX VDP1 : ombre, flammes de l'épée, étincelles, éclats, splash (docs/fx_file.md) ----
// Le jeu (0x060115F8 ombres, 0x0602940C autres FX, traduits) remplit la file 0x060E8F00 : une commande VDP1 « sprite agrandi » par
// entrée de 32 octets : +0xC bits 4-5 sens (0x10 miroir horizontal, 0x20 vertical), +0xE profondeur Z, +0x10 PMOD, +0x12 code
// couleur (palette 16 couleurs de la table VDP1 0x7A000 = code x 8), +0x14 adresse VRAM VDP1 de l'image / 8, +0x16 taille
// (largeur / 8 << 8 | hauteur), +0x18 XA, +0x1A YA, +0x1C XC, +0x1E YC (pixels de l'écran Saturn, origine au centre : vérifié dump FX1, fond VDP1 en -176..176 x -120..120).
// Images et palettes : fx.bin (outils/extraction/export_fx.py), lues à la demande et rangées dans la zone des effets (salle.c),
// comme 0x58000-0x76FFF de la VRAM VDP1 : une place par couple (image, palette), avec son nom GL de palette.
#define FX_VRAM  0x58000u
#define FX_GARIAN 0x48000u   // image VDP1 courante de Garian : ses images rémanentes (automate 0x2FB11C, docs/fx_file.md)
static FILE *fx_fichier;
static u32 fx_pix_taille, fx_pal_taille;
static u8 fx_pal[512];
typedef struct {
	u32 cle;           // image VRAM / 8 << 16 | code couleur
	u16 w3, x, y;      // taille (largeur / 8 << 8 | hauteur), rectangle dans la zone (largeur + 1, hauteur + 1)
	u8 presente;       // pixels copiés dans la zone
	u16 *pixels;       // lignes à copier au retour vertical (salle_zone_copier) ; NULL : rien
	u16 fait;          // lignes déjà copiées
	int pal_nom;       // palette (nom GL sans image, banque F), gardée par la place d'un rangement à l'autre ; -1 : pas encore
	u32 pal_fmt;
} PlaceFx;
static PlaceFx places_fx[SALLE_FX_PLACES] = { [0 ... SALLE_FX_PLACES - 1] = { .pal_nom = -1 } };
static int nb_places_fx;

bool sprites_fx_charger(const char *chemin) {
	FILE *f = fopen(chemin, "rb");
	u8 e[12];
	if (!f || fread(e, 1, 12, f) != 12 || memcmp(e, "FXB1", 4) != 0) {
		if (f)
			fclose(f);
		return false;
	}
	fx_pix_taille = *(u32 *)(e + 4);
	fx_pal_taille = *(u32 *)(e + 8);
	if (fx_pal_taille > sizeof(fx_pal) || fseek(f, 12 + fx_pix_taille, SEEK_SET) || fread(fx_pal, 1, fx_pal_taille, f) != fx_pal_taille) {
		fclose(f);
		return false;
	}
	fx_fichier = f;
	// Palettes des places créées ici, une fois : le rendu écrit GFX_PAL_FORMAT d'une place neuve avant sa copie (sprites_fx_tex),
	// et libnds ne donne l'adresse qu'à la création (fenêtre du retour vertical, salle_palette). Contenu écrit à la 1re copie
	// (fx_palette_ecrire). Même nombre de palettes en banque F qu'avant (au plus SALLE_FX_PLACES), créées plus tôt.
	static const u16 noir[16];
	for (int i = 0; i < SALLE_FX_PLACES; i++)
		while (!salle_palette(&places_fx[i].pal_nom, &places_fx[i].pal_fmt, noir))
			swiWaitForVBlank();
	return true;
}

// Images d'effet d'un module (PROGRAM.500-504, un par combat) : 3 slots notés par le service 0x2602BC (saturn_rt.c), prioritaires sur fx.bin tant que le
// module est chargé (le slot 2 recouvre la VRAM 0x58000 et les palettes 0x7A000 de fx.bin, comme sur la Saturn).
typedef struct {
	u32 module;   // bits 0-15 : n° du module ; bits 16-31 : paliers (0, sinon palettes suivant la première, chacune plus sombre
	              // d'un cran par composante : PROGRAM.497 0x261798), rangés là pour ne pas agrandir le .bss (choix d'Aru)
	u32 vram, flux, taille, pal_vram, pal_ram, pal_octets;
} FxSlot;
static FxSlot fx_slots[3];
static bool fx_slots_valides;


static bool fx_slot_valide(const FxSlot *s) {
	return (s->module & 0xFFFF) && (s->module & 0xFFFF) == saturn_module_n;
}

// Zone des effets vidée : places rendues (les noms de palette restent, réutilisés par les places suivantes).
static void fx_places_vider(void) {
	for (int i = 0; i < nb_places_fx; i++) {
		free(places_fx[i].pixels);
		places_fx[i].pixels = NULL;
		places_fx[i].presente = 0;
	}
	nb_places_fx = 0;
	salle_zone_effets_vider();
}

void sprites_fx_slot(int slot, u32 module, u32 vram, u32 flux, u32 taille, u32 pal_vram, u32 pal_ram, u32 pal_octets, u32 paliers) {
	if (slot < 0 || slot >= 3)
		return;
	fx_slots[slot] = (FxSlot){(module & 0xFFFF) | paliers << 16, vram & 0x7FFFF, flux, taille, pal_vram & 0x7FFFF, pal_ram, pal_octets};
	fx_places_vider();   // mêmes adresses VDP1, autres pixels
}

// Slot dont l'image décompressée contient l'adresse VDP1 `debut` (le plus proche en dessous), NULL si aucun.
static const FxSlot *fx_slot_de(u32 debut) {
	const FxSlot *r = NULL;
	for (int i = 0; i < 3; i++) {
		const FxSlot *s = &fx_slots[i];
		if (fx_slot_valide(s) && debut >= s->vram && debut - s->vram < PIXELS_MAX && (!r || s->vram > r->vram))
			r = s;
	}
	return r;
}

// LZSS de PROGRAM.500 (0x2602BC) : drapeaux par octet (bit à 1 = octet littéral), sinon b0 b1 -> position (b0 | (b1 & 0xF0) << 4)
// dans un anneau de 4096 octets (départ 0xFEE, 0xFEE premiers octets à 0), longueur (b1 & 15) + 3. L'anneau est relu dans la sortie
// (position n de la sortie = anneau (0xFEE + n) & 0xFFF) ; avant le début : 0 [0xFEE-0xFFF non effacés par le jeu : supposé 0].
// Décompresse au plus `max` octets dans pixels_ram ; renvoie le nombre d'octets produits.
static int lzss_fx(const FxSlot *s, int max) {
	// flux d'un seul tenant en RAM Saturn (saturn_bloc : RAM basse ou haute, sans page prêtée)
	const ram8 *p = s->taille ? saturn_bloc(s->flux, s->taille) : NULL;
	if (!p)
		return 0;
	const ram8 *fin = p + s->taille;
	int n = 0;
	u32 drapeaux = 0;
	while (n < max && p < fin) {
		drapeaux >>= 1;
		if (!(drapeaux & 0x100))
			drapeaux = RAM_O8_SUIV(p) | 0xFF00;
		if (drapeaux & 1) {
			if (p >= fin)
				break;
			pixels_ram[n++] = RAM_O8_SUIV(p);
			continue;
		}
		if (p + 2 > fin)
			break;
		u32 b0 = RAM_O8(p), b1 = RAM_O8(p + 1);
		p += 2;
		int d = (0xFEE + n - (int)(b0 | (b1 & 0xF0) << 4)) & 0xFFF;
		if (!d)
			d = 0x1000;
		for (int l = (b1 & 15) + 3; l > 0 && n < max; l--, n++)
			pixels_ram[n] = n >= d ? pixels_ram[n - d] : 0;
	}
	return n;
}

// Table de couleurs 4 bits du code `pal` (adresse VDP1 pal x 8 = 0x7A000 + 8 x (pal - 0xF400)) : slot de module, sinon fx.bin.
static bool fx_palette(u32 pal, u16 *palette) {
	u32 a = pal * 8;
	for (int i = 0; i < 3; i++) {
		const FxSlot *s = &fx_slots[i];
		const ram8 *q;
		if (fx_slot_valide(s) && a >= s->pal_vram && a - s->pal_vram + 32 <= s->pal_octets
		    && (q = saturn_bloc(s->pal_ram + a - s->pal_vram, 32)) != NULL) {
			for (int k = 0; k < 16; k++)
				palette[k] = RAM_L16(q + 2 * k) & 0x7FFF;
			return true;
		}
		// palette n (1..paliers-1) tirée de la première : chaque composante - n, 0 au plus bas (PROGRAM.497 0x261798)
		u32 n = (a - s->pal_vram) / 32;
		if (fx_slot_valide(s) && a >= s->pal_vram && !((a - s->pal_vram) & 31) && n < s->module >> 16
		    && (q = saturn_bloc(s->pal_ram, 32)) != NULL) {
			for (int k = 0; k < 16; k++) {
				s32 c = RAM_L16(q + 2 * k), r = (c & 31) - (s32)n, v = ((c >> 5) & 31) - (s32)n, b = ((c >> 10) & 31) - (s32)n;
				palette[k] = (r > 0 ? r : 0) | (v > 0 ? v : 0) << 5 | (b > 0 ? b : 0) << 10;
			}
			return true;
		}
	}
	u32 po = (pal - 0xF400u) * 8;
	if (pal < 0xF400u || po + 32 > fx_pal_taille)
		return false;
	for (int i = 0; i < 16; i++)
		palette[i] = ((fx_pal[po + 2 * i] << 8) | fx_pal[po + 2 * i + 1]) & 0x7FFF;
	return true;
}

// Pixels Saturn (4 bits, pixel de gauche dans les bits hauts) de l'image src x 8 dans pixels_ram : slot de module, sinon fx.bin.
static bool fx_pixels(u32 src, u32 octets) {
	u32 debut = src * 8;
	const FxSlot *s = fx_slot_de(debut);
	if (s) {   // décompressé à la demande depuis la RAM Saturn (PROGRAM.500 chargé en 0x260000), jusqu'à la fin de l'image
		u32 o = debut - s->vram;
#if PERF
		if (o + octets > perf_pixels_max)
			perf_pixels_max = o + octets;   // audit RAM : décompressé jusqu'à la fin de l'image
#endif
		if (o + octets > PIXELS_MAX || lzss_fx(s, o + octets) != (int)(o + octets))
			return false;
		memmove(pixels_ram, pixels_ram + o, octets);
		return true;
	}
#if PERF
	if (octets > perf_pixels_max)
		perf_pixels_max = octets;
#endif
	return debut >= FX_VRAM && debut - FX_VRAM + octets <= fx_pix_taille
	    && !fseek(fx_fichier, 12 + debut - FX_VRAM, SEEK_SET) && fread(pixels_ram, 1, octets, fx_fichier) == octets;
}

// Place du couple (image, palette) de l'entrée, NULL si elle n'est pas dans la zone.
static PlaceFx *fx_trouver(const FxEntree *x) {
	u32 cle = ((u32)x->src << 16) | x->pal;
	for (int i = 0; i < nb_places_fx; i++)
		if (places_fx[i].cle == cle && places_fx[i].w3 == x->w3)
			return &places_fx[i];
	return NULL;
}

// Place de l'entrée : trouvée, ou rangée dans la zone des effets (vidée si l'image n'y tient plus) avec ses pixels préparés pour
// le retour vertical : lignes de mots de 16 bits commençant au pixel x & 3, une colonne et une ligne transparentes en plus (la DS
// lit le texel u = largeur au bord de la commande), comme les cases des sprites. NULL si l'image est illisible.
static PlaceFx *fx_place(const FxEntree *x) {
	PlaceFx *p = fx_trouver(x);
	if (p)
		return p;
	int l = (x->w3 >> 8) * 8, h = x->w3 & 0xFF;
	u32 octets = l * h / 2;
	u16 palette[16];
	if (!l || !h || octets > PIXELS_MAX || !fx_palette(x->pal, palette) || !fx_pixels(x->src, octets))
		return NULL;
	u16 *buf = calloc((size_t)(((3 + l + 1 + 3) >> 2) * (h + 1)), 2);
	if (!buf)
		return NULL;
	u16 px, py;
	if (nb_places_fx == SALLE_FX_PLACES || !salle_zone_effet(l + 1, h + 1, &px, &py)) {
		fx_places_vider();
		if (!salle_zone_effet(l + 1, h + 1, &px, &py)) {
			free(buf);
			return NULL;
		}
	}
	int ph = px & 3, m = (ph + l + 1 + 3) >> 2;
	for (int y = 0; y < h; y++) {
		const u8 *s = pixels_ram + y * l / 2;
		u16 *d = buf + y * m;
		for (int i = 0; i < l; i++) {
			int v = (s[i >> 1] >> ((i & 1) ? 0 : 4)) & 15, q = ph + i;
			if (v != 15)   // indice 15 (fin VDP1) transparent, comme les sprites
				d[q >> 2] |= (u16)(v << (4 * (q & 3)));
		}
	}
	p = &places_fx[nb_places_fx++];
	p->cle = ((u32)x->src << 16) | x->pal;
	p->w3 = x->w3;
	p->x = px;
	p->y = py;
	p->presente = 0;
	p->pixels = buf;
	p->fait = 0;
	return p;
}

// Palette de la place, avec le décalage de couleur en cours (palettes.c) ; au retour vertical seulement. Faux si salle_palette
// la refuse (fenêtre passée ; 1re création après la ligne 209) : à refaire au retour vertical suivant.
static bool fx_palette_ecrire(PlaceFx *p) {
	u16 c[16], d[16];
	if (!fx_palette(p->cle & 0xFFFF, c))
		return true;   // pas de palette connue : rien à écrire
	palettes_decaler(c, d);
	return salle_palette(&p->pal_nom, &p->pal_fmt, d);
}

// Retour vertical : images demandées recopiées dans leur place, puis leur palette.
static void fx_vblank(void) {
	for (int i = 0; i < nb_places_fx; i++) {
		PlaceFx *p = &places_fx[i];
		if (!p->pixels)
			continue;
		if (!salle_zone_copier(p->x, p->y, (p->w3 >> 8) * 8 + 1, (p->w3 & 0xFF) + 1, (const u8 *)p->pixels, &p->fait)
		    || !salle_fenetre())
			break;   // fenêtre de copie passée : au prochain retour vertical
		if (!fx_palette_ecrire(p))
			break;   // palette refusée : copie finie gardée, palette refaite au retour vertical suivant (comme cases_vblank)
		free(p->pixels);
		p->pixels = NULL;
		p->presente = 1;
	}
}

// FX (ombre...) : palettes redécalées comme les autres sprites ; une palette écrite pendant le flash blanc du début de combat le
// gardait (ombre blanche ensuite). Appelée par sprites_palettes_refaire.
static bool fx_palettes_refaire(void) {
	for (int i = 0; i < nb_places_fx; i++)
		if (places_fx[i].presente) {
			if (!salle_fenetre() || !fx_palette_ecrire(&places_fx[i]))
				return false;
		}
	return true;
}

// Lit l'entrée q de la file et range son image. La Saturn a ses images d'effets en VRAM VDP1 ; ici une image nouvelle est copiée
// dans la zone des effets au retour vertical qui suit glFlush, avant que la scène ne soit dessinée (rendu.c dessiner_fx).
static void fx_lire_fin(FxEntree *x);
void sprites_fx_lire(u32 q, FxEntree *x) {
	x->sens = rd16s(q + 0xC) & 0xFFFF;
	x->prof = (s16)rd16s(q + 0xE);
	x->pm = rd16s(q + 0x10) & 0xFFFF;
	x->pal = rd16s(q + 0x12) & 0xFFFF;
	x->src = rd16s(q + 0x14) & 0xFFFF;
	x->w3 = rd16s(q + 0x16) & 0xFFFF;
	x->xa = (s16)rd16s(q + 0x18);
	x->ya = (s16)rd16s(q + 0x1A);
	x->xc = (s16)rd16s(q + 0x1C);
	x->yc = (s16)rd16s(q + 0x1E);
	fx_lire_fin(x);
}

// Commande VDP1 « sprite agrandi » d'un module en RAM Saturn (PROGRAM.497 : roses, tampon 0x268304 ; rendu.c) : +0 CMDCTRL (bits 4-5
// sens, bits 8-11 point fixe : 0 = deux coins A et C), +4 PMOD, +6 couleur, +8 image / 8, +0xA taille, +0xC XA, +0xE YA, +0x14 XC,
// +0x16 YC. Même lecture que la file : faux si ce n'est pas un sprite agrandi à deux coins. prof : profondeur du panneau.
bool sprites_vdp1_lire(u32 q, s32 prof, FxEntree *x) {
	const u32 ctrl = rd16s(q) & 0xFFFF;
	if ((ctrl & 0xF) != 1 || (ctrl & 0xF00))
		return false;
	x->sens = ctrl & 0x30;
	x->prof = prof;
	x->pm = rd16s(q + 4) & 0xFFFF;
	x->pal = rd16s(q + 6) & 0xFFFF;
	x->src = rd16s(q + 8) & 0xFFFF;
	x->w3 = rd16s(q + 0xA) & 0xFFFF;
	x->xa = (s16)rd16s(q + 0xC);
	x->ya = (s16)rd16s(q + 0xE);
	x->xc = (s16)rd16s(q + 0x14);
	x->yc = (s16)rd16s(q + 0x16);
	fx_lire_fin(x);
	return true;
}

static void fx_lire_fin(FxEntree *x) {
	bool v = false;   // module des slots déchargé (ou rechargé) : les images de la zone ne sont plus les bonnes
	for (int i = 0; i < 3; i++)
		v |= fx_slot_valide(&fx_slots[i]);
	if (v != fx_slots_valides) {
		fx_slots_valides = v;
		fx_places_vider();
	}
	if (fx_fichier && x->src * 8u != FX_GARIAN)
		fx_place(x);
}

// Texture de l'entrée : case fixe de Garian (image 0x48000 de la VRAM VDP1, images rémanentes) ou place de la zone des effets.
bool sprites_fx_tex(const FxEntree *x, Sprites *perso, SpriteTex *t) {
	if (x->src * 8u == FX_GARIAN) {   // copie de Garian : sa case fixe, comme 0x48000 où la Saturn n'a que l'image courante
		// image qui sera dans la case au prochain retour vertical, quand la scène s'affiche (comme sprites_tex)
		int k = perso && perso->a_case && perso->pal_nom >= 0 ? (perso->pixels ? perso->demandee : perso->courante) : -1;
		if (k < 0)
			return false;
		const DssImage *im = &perso->images[k];
		t->fmt = salle_zone_format(perso->cy, im->hauteur + 1);
		t->pal = perso->pal_fmt;
		t->du = perso->cx * 16;
		t->w = im->largeur;
		t->h = im->hauteur;
		return true;
	}
	// rangée par sprites_fx_lire ; image neuve (pixels en attente) : copiée par fx_vblank au retour vertical qui suit glFlush,
	// avant que le moteur 3D ne dessine cette scène (main.c apres_retour_vertical), comme les cases des sprites.
	const PlaceFx *c = fx_fichier ? fx_trouver(x) : NULL;
	if (!c || c->pal_nom < 0 || (!c->presente && !c->pixels))
		return false;
	t->fmt = salle_zone_format(c->y, (x->w3 & 0xFF) + 1);
	t->pal = c->pal_fmt;
	t->du = c->x * 16;
	t->w = (x->w3 >> 8) * 8;
	t->h = x->w3 & 0xFF;
	return true;
}

// Écran GAME OVER écrit en banque B (salle_zone_perdue) : zone des effets vidée (images recopiées à leur prochain usage), image
// de la case de Garian recopiée à la prochaine demande (sprites_tex), décor à renvoyer. Les cases des PNJ sont refaites à
// l'entrée de salle (sprites_ram_oublier).
void sprites_vram_perdue(void) {
	fx_places_vider();
	for (int i = 0; i < CHARGES_MAX; i++)
		if (charges[i] && charges[i]->a_case && !charges[i]->pixels)
			charges[i]->courante = -1;
	salle_zone_perdue();
}
