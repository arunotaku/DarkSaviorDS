// Images fixes (logos, écran titre DS) : nitro:/titre/<nom>.img (format : outils/extraction/images_titre.py).
// Lues par petits morceaux directement en VRAM (écritures de 16 bits) : aucune RAM gardée.
// Choix d'Aru : sur Saturn, 0BOOT.BIN joue des films Cinepak (logo Climax, PROGRAM.516 [supposé]) avant le titre ;
// la DS montre à la place deux images fixes pendant 2 secondes (docs/titre.md).
#include <nds.h>
#include <stdio.h>
#include <string.h>

#include "images.h"
#include "vdp2_rendu.h"

#define LOGOS_IMAGES 120   // 2 secondes à 60 images par seconde, fondus compris (durée choisie par Aru)
#define LOGOS_FONDU 16     // fondu depuis le blanc et vers le blanc : 16 images (choix d'Aru : « rapide »)

// Copie n octets du fichier vers la VRAM (ou la mémoire des palettes), qui n'accepte pas les écritures de 8 bits.
static bool copier(FILE *f, volatile u16 *dst, u32 n) {
	u16 tampon[256];
	while (n) {
		u32 k = n < sizeof(tampon) ? n : sizeof(tampon);
		if (fread(tampon, 1, k, f) != k)
			return false;
		for (u32 i = 0; i < k / 2; i++)
			*dst++ = tampon[i];
		n -= k;
	}
	return true;
}

bool image_afficher(const char *chemin, bool principal, int couche, int base_carte, int base_tuiles) {
	FILE *f = fopen(chemin, "rb");
	if (!f)
		return false;
	u8 entete[12];
	bool ok = fread(entete, 1, sizeof(entete), f) == sizeof(entete) && !memcmp(entete, "DSIM", 4);
	u16 bpp = entete[4] | entete[5] << 8, tuiles = entete[6] | entete[7] << 8, couleurs = entete[8] | entete[9] << 8;
	ok = ok && (bpp == 4 || bpp == 8) && couleurs <= 256;
	if (ok) {
		BgType type = bpp == 4 ? BgType_Text4bpp : BgType_Text8bpp;
		int bg = principal ? bgInit(couche, type, BgSize_T_256x256, base_carte, base_tuiles)
		                   : bgInitSub(couche, type, BgSize_T_256x256, base_carte, base_tuiles);
		ok = copier(f, principal ? BG_PALETTE : BG_PALETTE_SUB, couleurs * 2u)
			&& copier(f, bgGetMapPtr(bg), 32 * 24 * 2)
			&& copier(f, bgGetGfxPtr(bg), (u32)tuiles * bpp * 8);
	}
	fclose(f);
	return ok;
}

// Luminosité actuelle des deux écrans : -16 (noir) .. 16 (blanc), lue dans REG_MASTER_BRIGHT (mode 1 vers le blanc, 2 vers le noir).
static int lum_lire(void) {
	int v = REG_MASTER_BRIGHT, n = v & 31;
	n = n > 16 ? 16 : n;
	return (v >> 14 & 3) == 1 ? n : (v >> 14 & 3) == 2 ? -n : 0;
}

// Fondu vers le noir à la sortie du titre (choix de slot -> partie) : les deux écrans du titre noircissent en TITRE_SORTIE images,
// puis le noir est tenu (vdp2_rendu_noir_tenir) jusqu'à la fin de l'ouverture du jeu. Durée : celle du fondu du jeu (32 retours).
#define TITRE_SORTIE 32
void titre_fondu_noir(void) {
	int l0 = lum_lire();
	for (int i = 1; i <= TITRE_SORTIE && l0 > -16; i++) {
		setBrightness(3, l0 + (-16 - l0) * i / TITRE_SORTIE);
		swiWaitForVBlank();
	}
	setBrightness(3, -16);
	vdp2_rendu_noir_tenir();
}

static int blanc_images = -1;   // >= 0 : écrans blancs depuis les logos, images du titre dessinées depuis

void logos_afficher(void) {
	setBrightness(3, 16);   // blanc avant que l'image soit chargée
	videoSetMode(MODE_0_2D);
	videoSetModeSub(MODE_0_2D);
	vramSetBankA(VRAM_A_MAIN_BG);
	vramSetBankC(VRAM_C_SUB_BG);
	BG_PALETTE[0] = BG_PALETTE_SUB[0] = 0;
	// fond 0, carte en 0 (2 Ko), tuiles à 16 Ko (768 tuiles 8 bpp au plus = 48 Ko)
	bool haut = image_afficher("nitro:/titre/climax.img", true, 0, 0, 1);
	bool bas = image_afficher("nitro:/titre/sega.img", false, 0, 0, 1);
	videoSetMode(MODE_0_2D | DISPLAY_BG0_ACTIVE);
	videoSetModeSub(MODE_0_2D | DISPLAY_BG0_ACTIVE);
	if (haut || bas)
		for (int i = 0; i < LOGOS_IMAGES; i++) {
			// luminosité des deux écrans : 16 = blanc, 0 = normale (REG_MASTER_BRIGHT)
			int blanc = i < LOGOS_FONDU ? LOGOS_FONDU - i : i >= LOGOS_IMAGES - LOGOS_FONDU ? i - (LOGOS_IMAGES - LOGOS_FONDU) + 1 : 0;
			setBrightness(3, blanc * 16 / LOGOS_FONDU);
			swiWaitForVBlank();
		}
	// fin : écrans noirs, fonds rendus à leur état de départ, VRAM et palettes remises à zéro (le jeu reprend les banques ensuite)
	videoSetMode(MODE_0_2D);
	videoSetModeSub(MODE_0_2D);
	REG_BG0CNT = 0;
	REG_BG0CNT_SUB = 0;
	dmaFillWords(0, BG_PALETTE, 512);
	dmaFillWords(0, BG_PALETTE_SUB, 512);
	dmaFillWords(0, BG_GFX, 128 * 1024);       // banque A (fond principal en 0x06000000)
	dmaFillWords(0, BG_GFX_SUB, 128 * 1024);   // banque C
	// écrans laissés blancs (fin du fondu des logos) : le démarrage du jeu et la mise en place du titre (DS.png chargée sur l'écran
	// du bas puis écrans échangés) ne se voient pas ; titre_dessiner lève le blanc (logos_blanc_lever)
	if (haut || bas)
		blanc_images = 0;
	else
		setBrightness(3, 0);
}

// Appelée à chaque image dessinée du titre : 2 images d'attente (la 3D est montrée l'image d'après glFlush), puis fondu du blanc
// vers l'image en LOGOS_FONDU images, comme l'apparition des logos.
void logos_blanc_lever(void) {
	if (blanc_images < 0)
		return;
	int i = blanc_images++ - 2;
	if (i < 0)
		return;
	setBrightness(3, i >= LOGOS_FONDU ? 0 : (LOGOS_FONDU - i) * 16 / LOGOS_FONDU);
	if (i >= LOGOS_FONDU)
		blanc_images = -1;
}

// Écrans blancs tenus (fin du GAME OVER) : le titre qui suit lève le blanc comme après les logos.
static void blanc_tenir(void) {
	setBrightness(3, 16);
	blanc_images = 0;
	vdp2_rendu_lum_externe();
}

void logos_blanc_fin(void) {
	if (blanc_images < 0)
		return;
	blanc_images = -1;
	setBrightness(3, 0);
}

// --- Écran GAME OVER (choix d'Aru) : image GO.png (256 x 384 = les deux écrans) à la place de l'écran du jeu d'origine ---
// Sur Saturn, la défaite (combat : état 9 de 0x0600E22C, F050 portrait + WINNER, F0FF, 0x060FDCF4 = 2 ou 20, script 633) mène à la
// reprise 0x0600CF8E -> 0x0601E258, qui recharge le programme et repart de l'init (titre) ; l'écran « Garian has been vanquished.
// GAME OVER » (fond VDP2 entrelacé plein écran, dump GAME OVER pris à 0x060FDD44 = -1, PROGRAM.496 en 0x06030000) est montré
// pendant ce rechargement [supposé]. La DS le remplace dans son service 0x0601E258 (saturn_rt.c) : fondu de l'écran du jeu vers le
// noir, fondu depuis le noir vers l'image, image tenue, fondu vers le blanc, puis redémarrage au titre (qui sort du blanc).
// Haut : mode FB1 (VRAM B, 15 bits directs ; textures de la 3D perdues : la salle est reconstruite par la reprise). Bas : bitmap
// 8 bits BG3 de l'écran du bas (dialogue.c, base 4), console masquée ; palette et bitmap remis comme avant.
// Durées [choix d'Aru : « fondu un peu plus lent que les logos (16 images), fondu au noir lent »].
#define GO_FONDU 48    // images de fondu (entrée et sortie)
#define GO_TENUE 150   // images d'image tenue

static u16 go_pal_vue[256];

static bool go_lire(const char *chemin, volatile u16 *dst, u32 saut, u32 n) {
	FILE *f = fopen(chemin, "rb");
	if (!f)
		return false;
	bool ok = fseek(f, saut, SEEK_SET) == 0 && copier(f, dst, n);
	fclose(f);
	return ok;
}

static void go_luminosite(int i) {   // 0 : noir, GO_FONDU : normal
	setBrightness(3, -(16 - i * 16 / GO_FONDU));
}

void gameover_afficher(void) {
	volatile u16 *bmp = (volatile u16 *)BG_BMP_RAM_SUB(4);   // bitmap BG3 de dialogue.c (256 x 256, 8 bits)
	u32 dc = REG_DISPCNT, dcs = REG_DISPCNT_SUB;
	int l0 = lum_lire();   // fondu vers le noir depuis l'écran du jeu (déjà noir : rien)
	for (int i = 1; i <= GO_FONDU && l0 > -16; i++) {
		setBrightness(3, l0 + (-16 - l0) * i / GO_FONDU);
		swiWaitForVBlank();
	}
	setBrightness(3, -16);
	for (int i = 0; i < 256; i++)
		go_pal_vue[i] = BG_PALETTE_SUB[i];
	// bas : palette de l'image puis indices (fichier : 512 octets de palette, 256 x 192 indices)
	bool bas = go_lire("nitro:/titre/go_bas.b8", BG_PALETTE_SUB, 0, 512) && go_lire("nitro:/titre/go_bas.b8", bmp, 512, 256 * 192);
	// haut : VRAM B en direct
	vramSetBankB(VRAM_B_LCD);
	bool haut = go_lire("nitro:/titre/go_haut.fb", (volatile u16 *)VRAM_B, 0, 256 * 192 * 2);
	if (haut || bas) {
		REG_DISPCNT_SUB = (dcs & ~(DISPLAY_BG0_ACTIVE | DISPLAY_BG1_ACTIVE | DISPLAY_BG2_ACTIVE | DISPLAY_SPR_ACTIVE)) | DISPLAY_BG3_ACTIVE;   // barres de vie (NBG0 du bas) et console masquées
		if (haut)
			videoSetMode(MODE_FB1);
		for (int i = 0; i < GO_FONDU + GO_TENUE + GO_FONDU; i++) {
			if (i < GO_FONDU + GO_TENUE)
				go_luminosite(i < GO_FONDU ? i : GO_FONDU);
			else
				setBrightness(3, (i - GO_FONDU - GO_TENUE + 1) * 16 / GO_FONDU);   // vers le blanc
			swiWaitForVBlank();
		}
	}
	// fin : écrans blancs, état d'avant (le bitmap du bas est vidé : la fenêtre de texte est fermée en fin de combat)
	setBrightness(3, haut || bas ? 16 : -16);
	dmaFillWords(0, (void *)bmp, 256 * 192);
	for (int i = 0; i < 256; i++)
		BG_PALETTE_SUB[i] = go_pal_vue[i];
	vramSetBankB(VRAM_B_TEXTURE);
	REG_DISPCNT = dc;
	REG_DISPCNT_SUB = dcs;
	if (haut || bas)
		blanc_tenir();
	else {
		setBrightness(3, 0);
		vdp2_rendu_lum_externe();
	}
}
