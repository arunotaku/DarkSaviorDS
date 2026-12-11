// Écran titre PROGRAM.506 sur DS : écrans inversés pendant le titre, DS.png en haut, fonds VDP2 du titre en bas.
// Choix d'Aru : PAS de carrousel 3D sur DS (trop lent, difficile à rendre à l'identique). L'écran du bas montre le fond
// blanc couvert de logos « Dark Savior » (NBG1, BG3) et le menu des sauvegardes du jeu (fenêtres NBG0, BG1). Ni sol RBG0 ni 3D
// (vdp2_rendu.c : titre_vblank ; BG0 éteint ici). Les écritures du titre dans la VRAM VDP1 (images des sprites, 0x060315A4) sont ignorées, la copie de la liste
// VDP1 (0x06031C90) n'est pas faite (titre.c). Pour remettre un jour le carrousel : docs/titre.md, « Carrousel 3D (retiré) ».
// - Écrans : lcdMainOnBottom() pendant le titre : le moteur principal (fonds VDP2, vdp2_rendu.c) passe en bas, le moteur
//   secondaire (en temps normal : console, carnet, fenêtre de texte) en haut, où il ne montre que DS.png.
#include <nds.h>
#include <string.h>

#include "saturn_rt.h"
#include "images.h"
#include "titre.h"

static bool actif;   // écrans du titre en place
bool titre_ecran_actif(void) { return actif; }

static u32 dispcnt_sub, bg1cnt_sub;
static u16 palette_sub[256];   // palette de l'écran secondaire (console, fenêtre de texte), rendue à la fin du titre

// DS.png sur le fond 1 de l'écran secondaire (texte 8 bpp) : tuiles dans la zone de la fenêtre de texte (bitmap 0x10000-0x1FFFF,
// dialogue.c, vide pendant le titre), carte en 0xB800 (entre la carte de la console 0xB000 et sa police 0xC000).
#define DS_TUILES 4    // 0x10000
#define DS_CARTE 23    // 0xB800

void titre_debut(void) {
	dispcnt_sub = REG_DISPCNT_SUB;
	bg1cnt_sub = REG_BG1CNT_SUB;
	memcpy(palette_sub, (const void *)BG_PALETTE_SUB, sizeof(palette_sub));
	REG_DISPCNT_SUB = MODE_5_2D;   // rien d'affiché pendant le chargement de l'image
	if (image_afficher("nitro:/titre/ds.img", false, 1, DS_CARTE, DS_TUILES))
		REG_DISPCNT_SUB = MODE_5_2D | DISPLAY_BG1_ACTIVE;
	lcdMainOnBottom();
	REG_DISPCNT &= ~DISPLAY_BG0_ACTIVE;   // pas de 3D pendant le titre (choix d'Aru)
	actif = true;
}

// Rend l'écran secondaire tel qu'avant le titre.
static void ecrans_normaux(void) {
	lcdMainOnTop();
	REG_DISPCNT_SUB = dispcnt_sub;
	REG_BG1CNT_SUB = bg1cnt_sub;
	memcpy((void *)BG_PALETTE_SUB, palette_sub, sizeof(palette_sub));
}

// Tuiles de DS.png effacées : la zone est celle de la fenêtre de texte (bitmap du fond 3, dialogue.c), vide hors du titre.
static void ds_effacer(void) {
	dmaFillWords(0, (u8 *)BG_GFX_SUB + DS_TUILES * 0x4000, 0x10000);
	dmaFillWords(0, (u8 *)BG_GFX_SUB + DS_CARTE * 0x800, 0x800);
}

void titre_fin(void) {
	if (!actif)
		return;
	actif = false;
	logos_blanc_fin();   // titre quitté avant la fin du fondu : écrans rendus
	titre_fondu_noir();  // choix du slot -> partie : fondu vers le noir, tenu jusqu'à l'ouverture du jeu (images.c)
	ds_effacer();
	ecrans_normaux();
	REG_DISPCNT |= DISPLAY_BG0_ACTIVE;   // 3D du jeu
}

// Menu des sauvegardes sur l'écran du bas, 1 px = 1 px (maquette d'Aru ; trois boutons) :
// Load < > Begin < > Erase en haut, les 3 slots (32 cases = toute la largeur de la DS) en dessous ; la fenêtre du haut (« Start game
// with data saved in Sega Saturn ») n'est pas montrée (pas de choix de mémoire sur DS). Places Saturn des fenêtres (cases NBG0)
// [vérifié : carte 0x7C000 du dump Ymir « MENU SAVE ON LOAD »] : bouton 0 (0, 7) 9 x 4, bouton 1 (0, 11) 9 x 4, slots (10, 7),
// (10, 14), (10, 21) 32 x 6. Le bouton Begin de la DS est dessiné par titre.c en (0, 15) (cases vides du menu).
// Tout le BG1 descend de TITRE_DECALAGE_Y px : boutons à 5 px du haut, slots une case plus haut (3 px plus haut qu'avant).
enum { F_LOAD, F_ERASE, F_BEGIN, F_SLOT };
static const Fenetre_rect menu[] = {
	{0, 7, 9, 4, 0, 0},       // Load (bouton Begin du jeu, texte changé par titre.c)
	{0, 11, 9, 4, 23, 0},     // Erase
	{0, 15, 9, 4, 11, 0},     // Begin (partie neuve, ajout DS)
	{10, 7, 32, 6, 0, 5},     // slot 1
	{10, 14, 32, 6, 0, 11},   // slot 2
	{10, 21, 32, 6, 0, 17},   // slot 3
};
#define NB_MENU (int)(sizeof(menu) / sizeof(menu[0]))

int titre_fenetres(Fenetre_rect *r, int max) {
	int n = NB_MENU < max ? NB_MENU : max;
	memcpy(r, menu, n * sizeof(*r));
	return n;
}

// Stylet (ajout DS, demande d'Aru) : un appui sur une fenêtre devient la suite de touches que titre.c attend, une par image de
// logique, avec une image relâchée entre deux (le jeu ne voit que les nouveaux appuis). Boutons (états 1 et 2) : gauche / droite de
// la DS jusqu'au bouton (titre.c les change en haut / bas Saturn) puis A. Slot n : haut / bas jusqu'au slot (0x06036638) puis A
// (états 4, 5, 8, 9 : 0x06030E50). Dans les états 1 et 2, un slot touché vaut le bouton choisi. Touches : droite 0x8000,
// gauche 0x4000, haut 0x1000, bas 0x2000, A 0x0400.
#define T_DROITE 0x8000u
#define T_GAUCHE 0x4000u
#define T_HAUT 0x1000u
#define T_BAS 0x2000u
#define T_A 0x0400u
static u16 file[16];
static int file_n, file_i;

static void ajouter(u16 t) {
	if (file_n + 2 <= (int)(sizeof(file) / sizeof(file[0]))) {
		file[file_n++] = t;
		file[file_n++] = 0;
	}
}

uint16_t titre_tactile(void) {
	static bool avant;
	bool appui = keysHeld() & KEY_TOUCH;
	if (appui && !avant && file_i >= file_n) {
		touchPosition tp;
		touchRead(&tp);
		int py = tp.py - TITRE_DECALAGE_Y, touche = -1;
		for (int i = 0; i < NB_MENU; i++)
			if (tp.px >= menu[i].dx * 8 && tp.px < (menu[i].dx + menu[i].l) * 8 && py >= menu[i].dy * 8 &&
			    py < (menu[i].dy + menu[i].h) * 8)
				touche = i;
		u32 etat = rd32(A(0x06036630u));
		file_n = file_i = 0;
		if (touche >= 0 && (etat == 1 || etat == 2)) {
			int voulu = touche == F_LOAD ? TITRE_LOAD : touche == F_BEGIN ? TITRE_BEGIN : touche == F_ERASE ? TITRE_ERASE : titre_choix();
			for (int cur = titre_choix(); cur != voulu; cur += cur < voulu ? 1 : -1)
				ajouter(cur < voulu ? T_DROITE : T_GAUCHE);
			ajouter(T_A);
		} else if (touche >= F_SLOT && (etat == 4 || etat == 5 || etat == 8 || etat == 9)) {
			int voulu = touche - F_SLOT, cur = (int)rd32(A(0x06036638u));
			for (; cur < voulu; cur++)
				ajouter(T_BAS);
			for (; cur > voulu; cur--)
				ajouter(T_HAUT);
			ajouter(T_A);
		}
	}
	avant = appui;
	return file_i < file_n ? file[file_i++] : 0;
}

// Écritures du titre dans la VRAM VDP1 (images et commandes du carrousel) : ignorées, pas de carrousel sur DS.
void titre_vdp1_ecrire(uint32_t a, uint32_t v, int taille) {
	(void)a; (void)v; (void)taille;
}

// Une image du titre : le blanc des logos est levé (images.c), fondu vers DS.png en haut et le menu en bas.
void titre_dessiner(void) {
	logos_blanc_lever();
}

