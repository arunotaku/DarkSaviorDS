// Carnet de Garian sur l'écran du bas, 1 px = 1 px, centré.
// Le jeu le dessine lui-même : l'automate 0x002A0E50 et les écrans de PROGRAM.004 sont traduits (generer_saturn_c.py, CARNET) et
// écrivent dans la copie du VDP2 de saturn_rt.c. Ici, seulement la conversion de la fenêtre NBG0 vers le moteur 2D du bas.
// Format [vérifié : dumps MENU_CARNET, INVENTAIRE, VIANDE_INVENTAIRE] :
//  - carte NBG0 en VRAM 0x7C000 : 64 x 64 mots ; n° de caractère = 0x3000 | (mot & 0xFFF), palette = 0x70 | (mot >> 12)
//    (suppléments de PNCN0 = 0xC0EC) ;
//  - caractère 8 x 8, 4 bits/pixel, 32 octets en VRAM 0x60000 + n° * 32 ; pixel gauche = demi-octet fort ;
//  - couleur = CRAM[palette * 16 + v] = CRAM[0x700 + (mot >> 12) * 16 + v] (RGB555, même ordre que la DS) ; v = 0 transparent
//    [vérifié : carnet rejoué hors DS depuis l'état de départ, couleurs écrites en 0x700-0x7FF ; 0x600 était faux] ;
//  - une partie des caractères (cadre, onglets) est posée au démarrage du jeu : saturn_rt.c charge le VDP2 du démarrage (vdp2.bin) ;
//  - fenêtre du carnet : colonnes 7-36, lignes 5-24 (240 x 160 px), posée en (8, 16) sur l'écran du bas (256 x 192).
#include <nds.h>

#include "carnet.h"
#include "fenetres.h"
#include "reglages_titrages.h"
#include "saturn_rt.h"

#define CARTE 0x1C000u   // 0x7C000 dans la VRAM Saturn (décalages depuis 0x60000)
#define COL0 7
#define LIG0 5
#define COLS 30
#define LIGS 20
#define CRAM_FENETRE 0x700u
// VRAM de l'écran du bas : console (carte 0xB000, caractères 0xC000) et fenêtre de texte (bitmap 0x10000) restent en place.
#define BG_CARTE 20   // 0xA000
#define BG_CAR 0      // 0x0000-0x963F : caractère 0 vide + 600 caractères 8 bits/pixel (un par case de la fenêtre)

// VRAM Saturn à partir de 0x60000 + o : 32 octets lus au plus, jamais à cheval sur une page de 4 Ko (cases et caractères alignés).
static const u8 *vram_octets(u32 o) {
	static const u8 zeros[32];
	const u8 *p = vdp2_page((0x60000u + o) & ~0xFFFu);   // page à 0 : NULL
	return p ? p + (o & 0xFFF) : zeros;
}

// Écran du système en cours (saturn_systeme_actif), sauf les slots de sauvegarde : montrés comme une fenêtre (fenetres.c, zone
// de l'enfant 0x2D026C), comme sur Saturn ; leur message passe par dialogue.c.
// Seulement si la page du système (enfant 0x2D026C) est montrée (+0x18 bit 0x40) : 0xC0 dans toutes les captures Ymir d'écrans
// du système (CARNET_A/B/C, MENU CARNET, INVENTAIRE, EQUIP_NONE, STATUS_GARIAN, JACK_HP, OPTION_FAST, OISEAU SLOTS SAVES, COMBAT
// RESULTATS), 0x80 pendant un message (PENDANT VIANDE). Le mode système dure aussi pendant les images modales 0x29419C (dialogue.c)
// d'une question sans page, ex. « Use another captured monster? » (0x2A6134 : 0x2A5438 + 0x29419C tant que 0x2FB03D) : le carnet
// prenait l'écran du bas et le Oui/Non de dialogue.c n'était pas dessiné [mesuré : ds_mode.bin, entrée système 0x29419C].
static bool actif(void) {
	return saturn_systeme_actif && (rd8(A(0x002D026Cu) + 0x18) & 0x40) && !fenetres_page_sauvegarde() && !fenetres_page_portrait();
}

static int bg = -1;
static u32 dispcnt_avant;
static bool ouvert;

bool carnet_systeme_actif(void) {
	return actif();
}

bool carnet_ouvert(void) {
	return ouvert;
}

static void ouvrir(void) {
	dispcnt_avant = REG_DISPCNT_SUB;   // avant bgInitSub, qui peut activer BG1
	if (bg < 0) {
		bg = bgInitSub(1, BgType_Text8bpp, BgSize_T_256x256, BG_CARTE, BG_CAR);
		bgSetPriority(bg, 0);
		u16 *carte = bgGetMapPtr(bg);
		for (int k = 0; k < 32 * 32; k++)
			carte[k] = 0;
		for (int j = 0; j < LIGS; j++)
			for (int i = 0; i < COLS; i++)
				carte[(2 + j) * 32 + 1 + i] = 1 + j * COLS + i;
		u16 *car = bgGetGfxPtr(bg);
		for (int k = 0; k < 32; k++)
			car[k] = 0;
	}
	// position : pivot central en px (reglages/titrages.xml) ; la carte pose la fenêtre en (8, 16), le défilement fait le reste
	REG_BG1HOFS_SUB = 8 - (REG_CARNET_X - COLS * 4);
	REG_BG1VOFS_SUB = 16 - (REG_CARNET_Y - LIGS * 4);
	// Ses caractères (0x0000-0x963F) sont aussi les tuiles du NBG0 du bas (vdp2_rendu.c n0_bas) : BG2 éteint, BG1 pas encore
	// montré ; carnet_image le montre après avoir écrit les 600 caractères (montrer). Avant : BG1 montré ici, avant
	// l'écriture faite pendant l'affichage : à l'ouverture, une image du carnet rayée par les tuiles des barres de vie (capture
	// d'Aru, choix d'un monstre capturé ; plus visible depuis que n0_bas prend toute la zone, 601 tuiles).
	REG_DISPCNT_SUB = dispcnt_avant & ~(DISPLAY_BG1_ACTIVE | DISPLAY_BG2_ACTIVE);
	ouvert = true;
}

static void montrer(void) {
	// console et fenêtre de texte masquées ; palettes étendues : le carnet garde ses 256 couleurs sans toucher aux leurs
	REG_DISPCNT_SUB = (dispcnt_avant & ~(DISPLAY_BG0_ACTIVE | DISPLAY_BG1_ACTIVE | DISPLAY_BG2_ACTIVE | DISPLAY_BG3_ACTIVE))
	                  | DISPLAY_BG1_ACTIVE | DISPLAY_BG_EXT_PALETTE;
}

static void fermer(void) {
	// BG2 (NBG0 du bas, vdp2_rendu.c) laissé éteint : ses tuiles sont dans la zone des caractères du carnet, qui vient de les
	// écraser ; n0_bas le rallume quand il les a refaites (au prochain retour vertical).
	REG_DISPCNT_SUB = dispcnt_avant & ~DISPLAY_BG2_ACTIVE;
	ouvert = false;
}

static u16 melange(u16 c, u16 f, u32 n) {
	u16 r = 0;
	for (int i = 0; i < 15; i += 5)
		r |= (((c >> i & 31) * (31 - n) + (f >> i & 31) * (n + 1)) >> 5) << i;
	return r;
}

// Palette du carnet : CRAM 0x700-0x7FF -> palette étendue n° 0 du BG1 (VRAM H), seulement si elle a changé.
// Tant que la VRAM H est rendue au processeur (VRAM_H_LCD), le BG1 du bas n'a plus de palette : chaque point du carnet dessiné à
// ce moment sort noir. Règle (docs/affichage_ds.md §2) : la VRAM H n'est écrite qu'ici et dans vdp2_rendu_palette_bas, appelés
// en tout premier après swiWaitForVBlank (main.c). La CRAM lue ici est celle que lira carnet_image juste après (la logique du
// jeu ne tourne pas entre les deux) : aucune image de retard.
void carnet_palette(void) {
	if (!actif())
		return;
	static u16 palette[256];
	static bool palette_ok;
	const u8 *cram = saturn_vdp2_cram + 2 * CRAM_FENETRE;
	bool change = !palette_ok;
	// Calcul de couleur du NBG0 (CCCTL N0CCEN, ratio CCRNA : la couleur pèse (31 - n) / 32, le dessous (n + 1) / 32) ; dessous = fond du bas.
	const bool cc = saturn_vdp2_reg[0xED] & 1;
	const u32 n = saturn_vdp2_reg[0x109] & 31;
	const u16 fond = BG_PALETTE_SUB[0];
	for (int c = 0; c < 256; c++) {
		u16 w = (cram[2 * c] << 8) | cram[2 * c + 1], v = w & 0x7FFF;
		if (cc && (w & 0x8000))   // couleur à bit 15 : mélangée à ce qu'il y a derrière (carré témoin WINDOW, noir 0x8000), comme la fenêtre de texte
			v = melange(v, fond, n);
		change |= v != palette[c];
		palette[c] = v;
	}
	if (change) {
		vramSetBankH(VRAM_H_LCD);
		for (int c = 0; c < 256; c++)
			VRAM_H_EXT_PALETTE[1][0][c] = palette[c];
		vramSetBankH(VRAM_H_SUB_BG_EXT_PALETTE);
		palette_ok = true;
	}
}

void carnet_image(void) {
	if (!actif()) {
		if (ouvert)
			fermer();
		return;
	}
	bool ouverture = !ouvert;
	if (ouverture)
		ouvrir();
	// caractères : chaque case de la fenêtre -> son caractère 8 bits/pixel (valeur = palette * 16 + v, 0 = transparent)
	u16 *car = (u16 *)bgGetGfxPtr(bg) + 32;
	for (int j = 0; j < LIGS; j++)
		for (int i = 0; i < COLS; i++, car += 32) {
			const u8 *m = vram_octets(CARTE + 2 * ((LIG0 + j) * 64 + COL0 + i));
			u32 pn = (m[0] << 8) | m[1], pal = (pn >> 12) << 4;
			u32 n = pn & 0xFFF;   // + 0x3000 : 0x60000 + n * 32 dans la VRAM Saturn
			const u8 *s = vram_octets(n * 32);
			for (int k = 0; k < 32; k++) {
				u32 b = s[k], g = b >> 4, d = b & 15;
				car[k] = (g ? pal | g : 0) | (d ? pal | d : 0) << 8;
			}
		}
	if (ouverture)
		montrer();
}

// Tactile du carnet. Gestionnaire de pages 0x29839C, état en 0x2D03A8 (bloc 0x2D026C + 0x13C) ; chaque page attend une touche
// dans l'état 0x?30 et, quand son index change, passe elle-même dans l'état 0x?20 (curseur et description redessinés).
// On écrit l'index et cet état comme le ferait le jeu : le curseur saute sans parcours.
// - ITEM (0x300 -> 0x299080) [vérifié : désassemblage 0x29919C-0x2993E6 + dumps CARNET_A/B/C] : index 0x2D0348, premier objet
//   visible 0x2D034C (multiple de 3), 0x311 = liste défilée, nombre d'objets octet 0x2A718F ; 12 visibles (3 x 4).
// - JACK (0x200 -> 0x298E06) [vérifié : dumps JACK_HP/JACK_HINT + désassemblage] : 4 lignes HP, HINT, LEVEL UP, OPTION,
//   index 0x2D0350.
// - OPTION de JACK (0x500 -> 0x299756) [vérifié : désassemblage 0x299884-0x299C24 + dumps OPTION_FAST/MID, OPTIONS_STEREO] :
//   ligne r (0 MESSAGE, 1 SOUND, 2 WINDOW) attend en 0x540 + r, valeur en 0x2D0354 + 4 r ; gauche/droite -> 0x530 + r
//   (valeur redessinée), haut/bas -> 0x520 + r' (entrée dans la ligne r' : laissée aux flèches du jeu, l'écrire directement
//   dessinait la ligne LEVEL UP de JACK par-dessus SOUND [supposé]), A enregistre dans 0x2FB004 + r, B -> 0x210 (JACK).
//   WINDOW : la valeur est le bouton LIGHT / DARK (0x2D035C) ; A applique un cran (0x2FB006) [supposé : désassemblage 0x299AC4].
// - EQUIP (0x400 -> 0x299414, attente 0x299546) [vérifié : désassemblage + dump EQUIP_NONE] : index 0x2D0344, changement
//   0x420 ; liste = la même que ITEM (nombre 0x2A718F, n° 0x2A7190), objet 40 = « None ». Défilement au-delà de 12 : à voir.
// - STATUS (0x100 -> 0x2988C0, attente 0x298A9A) [vérifié : désassemblage + dump STATUS_GARIAN] : index 0x2D032C,
//   changement 0x120 ; personnages capturés 0x2FB0C4 (12 max, 3 x 4), nombre 0x2FB0C3.
// - Onglets (0x10-0x30, 0x2985AC) [vérifié : désassemblage 0x298692-0x298888 + dumps] : n° en 0x2D0320 (0 JACK, 1 ITEM,
//   2 EQUIP, 3 STATUS), 0x30 = attente, A ouvre la page (0x200, 0x300, 0x400, 0x100) ; B dans une page = retour aux onglets.
//   À l'écran, l'onglet n est toujours à la même hauteur (32 + 32 n), à gauche s'il est <= page ouverte, sinon à droite.
// Positions mesurées sur captures melonDS / Ymir (écran du bas DS). Appui sur une case : elle est choisie ; appui bref sur la
// case déjà choisie = A (appui long : rien) ; glisser vertical = défiler (ITEM).
#define PAGE_ETAT A(0x002D03A8u)
#define ONGLET A(0x002D0320u)
#define APPUI_BREF 15     // images d'écran (1/4 s) : relâché avant = validation de la case déjà choisie

typedef struct {
	u32 attente, change, defile;   // états du jeu (defile = 0 : pas de défilement)
	u32 index, haut, nb;           // adresses (haut = 0 : liste fixe ; nb = octet du nombre de cases, 0 : toutes)
	int x, y, px, py, cols, ligs;  // grille à l'écran
} Page;

static const Page pages[] = {
	{0x330, 0x320, 0x311, A(0x002D0348u), A(0x002D034Cu), A(0x002A718Fu), 24, 48, 32, 24, 3, 4},   // ITEM
	{0x230, 0x220, 0, A(0x002D0350u), 0, 0, 16, 48, 104, 24, 1, 4},                          // JACK
	{0x430, 0x420, 0, A(0x002D0344u), 0, A(0x002A718Fu), 24, 48, 32, 24, 3, 4},                 // EQUIP
	{0x130, 0x120, 0, A(0x002D032Cu), 0, 0x002FB0C3u, 24, 48, 32, 24, 3, 4},                 // STATUS
};
// page OPTION : boutons de chaque ligne (x début, x fin), lignes de y 60 + 32 r à 86 + 32 r
static const u8 option_x[3][3][2] = {{{24, 54}, {55, 86}, {87, 118}}, {{26, 70}, {74, 116}, {0, 0}}, {{24, 58}, {86, 120}, {0, 0}}};
static int option_l = -1, option_c;   // bouton touché

static const u32 page_onglet[4] = {0x230, 0x330, 0x430, 0x130};   // état d'attente de la page de chaque onglet

static const Page *page_ouverte(void) {
	u32 e = rd32(PAGE_ETAT);
	for (unsigned k = 0; k < sizeof pages / sizeof *pages; k++)
		if (pages[k].attente == e)
			return &pages[k];
	return 0;
}

static int nombre(const Page *p) {
	return p->nb ? (int)rd8(p->nb) : p->cols * p->ligs;
}

static int case_sous(const Page *p, int x, int y) {
	int dx = x - p->x, dy = y - p->y;
	if (dx < 0 || dy < 0 || dx >= p->cols * p->px || dy >= p->ligs * p->py)
		return -1;
	return dy / p->py * p->cols + dx / p->px;
}

static int appui = -1;          // case touchée, lue à la prochaine image de logique
static int glisse;              // lignes à défiler (+ bas, - haut)
static int y_depart, duree;
static bool dans_grille, sur_choisie, valider, relache;
static int onglet = -1, onglet_attente;   // onglet touché, en cours d'ouverture

// onglet sous le stylet (bords gauche et droit de la fenêtre), -1 sinon
static int onglet_touche(int x, int y) {
	if ((x < 24 || x >= 228) && y >= 32 && y < 160)
		return (y - 32) / 32;
	return -1;
}

void carnet_toucher(u32 held, u32 down) {
	if (!actif()) {
		appui = -1;
		glisse = 0;
		onglet = -1;
		option_l = -1;
		dans_grille = sur_choisie = valider = false;
		return;
	}
	if (!(held & KEY_TOUCH)) {
		// relâché : appui bref sur la case déjà choisie (petit mouvement toléré, pas de défilement) = A
		if (dans_grille && sur_choisie && duree <= APPUI_BREF)
			valider = true;
		dans_grille = sur_choisie = false;
		return;
	}
	duree++;
	touchPosition tp;
	touchRead(&tp);
	// mesure parasite (fréquente à l'appui et au relâchement) : point nul ou saut de plus de 16 px en une image, ignorée
	static int x_avant, y_avant;
	bool saut = !(down & KEY_TOUCH) && (tp.px - x_avant > 16 || x_avant - tp.px > 16 || tp.py - y_avant > 16 || y_avant - tp.py > 16);
	if (tp.px == 0 && tp.py == 0)
		return;
	x_avant = tp.px;
	y_avant = tp.py;
	if (saut)
		return;
	const Page *p = page_ouverte();
	if (down & KEY_TOUCH) {
		int o = onglet_touche(tp.px, tp.py);
		if (o >= 0) {
			option_l = -1;
			onglet = o;
			onglet_attente = 0;
		}
		u32 e = rd32(PAGE_ETAT);
		if (e >= 0x540 && e <= 0x542) {   // page OPTION
			int r = (tp.py - 60) / 32, dy = (tp.py - 60) % 32;
			if (tp.py >= 60 && r < 3 && dy < 26)
				for (int k = 0; k < 3; k++)
					if (option_x[r][k][1] && tp.px >= option_x[r][k][0] && tp.px <= option_x[r][k][1]) {
						if (r == (int)(e - 0x540) && k == (int)rd32(A(0x002D0354u) + 4 * r)) {
							dans_grille = sur_choisie = true;   // validation (A) décidée au relâchement
							y_depart = tp.py;
							duree = 0;
							return;
						} else {
							option_l = r;
							option_c = k;
						}
					}
			dans_grille = sur_choisie = false;
			return;
		}
		int c = p ? case_sous(p, tp.px, tp.py) : -1;
		dans_grille = c >= 0;
		y_depart = tp.py;
		duree = 0;
		sur_choisie = false;
		if (c >= 0) {
			if ((p->haut ? (int)rd32(p->haut) : 0) + c == (int)rd32(p->index))
				sur_choisie = true;   // validation décidée au relâchement
			else
				appui = c;            // autre case : choisie tout de suite
		}
		return;
	}
	// stylet tenu : chaque hauteur de case parcourue défile d'une ligne (vers le haut = objets suivants), sans validation
	if (dans_grille && p && p->defile && duree >= 4 && (tp.py - y_depart >= p->py || y_depart - tp.py >= p->py)) {
		glisse += tp.py < y_depart ? 1 : -1;
		y_depart = tp.py;
		appui = -1;
		sur_choisie = false;
	}
}

u32 carnet_pad(void) {
	if (!actif())
		return 0;
	if (relache) {   // le jeu lit les touches enfoncées à cette image : une image sans touche entre deux appuis
		relache = false;
		return 0;
	}
	if (onglet >= 0) {   // onglet touché : retour aux onglets (B) si une page attend une touche, puis n° d'onglet et A
		u32 e = rd32(PAGE_ETAT);
		if (++onglet_attente > 90) {   // 3 s sans état reconnu : abandon
			onglet = -1;
			return 0;
		}
		if (e == 0x30) {
			if (rd32(ONGLET) != (u32)onglet)
				wr32(ONGLET, onglet);   // A lit le n° d'onglet à cette image
			onglet = -1;
			relache = true;
			return 0x0400;
		}
		if (((e & 0xFF) == 0x30 || (e >= 0x540 && e <= 0x542)) && e != page_onglet[onglet]) {
			relache = true;
			return 0x0100;
		}
		if (e == page_onglet[onglet])   // déjà sur la page de cet onglet
			onglet = -1;
		return 0;
	}
	u32 e = rd32(PAGE_ETAT);
	if (e >= 0x540 && e <= 0x542) {   // page OPTION
		int r = e - 0x540;
		if (valider) {
			valider = false;
			relache = true;
			return 0x0400;
		}
		if (option_l < 0)
			return 0;
		if (option_l != r) {   // changer de ligne par les flèches du jeu (1 ou 2 appuis) ; la valeur sera posée ensuite
			relache = true;
			return option_l > r ? 0x2000 : 0x1000;
		}
		if ((int)rd32(A(0x002D0354u) + 4 * r) != option_c) {
			wr32(A(0x002D0354u) + 4 * r, option_c);
			wr32(PAGE_ETAT, 0x530 + r);
		}
		option_l = -1;
		return 0;
	}
	const Page *p = page_ouverte();
	if (!p) {   // page sans tactile, ou occupée (dessin, menu Utiliser...)
		appui = -1;
		glisse = 0;
		return 0;
	}
	int n = nombre(p), haut = p->haut ? (int)rd32(p->haut) : 0, index = (int)rd32(p->index);
	if (glisse) {
		int max = n > p->cols * p->ligs ? (n - p->cols * p->ligs + p->cols - 1) / p->cols * p->cols : 0;
		int h = haut + (glisse > 0 ? p->cols : -p->cols);
		glisse += glisse > 0 ? -1 : 1;
		if (h < 0 || h > max)
			return 0;
		int i = index + h - haut;
		if (i >= n) i -= p->cols;
		wr32(p->haut, h);
		wr32(p->index, i);
		wr32(PAGE_ETAT, p->defile);
		return 0;
	}
	if (valider) {
		valider = false;
		relache = true;
		return 0x0400;
	}
	if (appui < 0)
		return 0;
	int i = haut + appui;
	appui = -1;
	if (i >= n || i == index)
		return 0;   // case vide ou déjà choisie
	wr32(p->index, i);
	wr32(PAGE_ETAT, p->change);
	return 0;
}
