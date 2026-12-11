// Palettes des textures 3D quand le jeu les change après coup (docs/fx_palettes.md). Deux effets du jeu, une seule réponse : la
// palette 16 couleurs DS des textures concernées est refaite au retour vertical.
//
// 1. Palettes VDP1 animées [vérifié : désassemblage, dump BARREAUXROUGES BILAN] : 0x0601E374 (entrée de salle) remplit 4
//    emplacements 0x060FE104 (8 o : script, +4 indice, +5 délai, bit 7 = sans boucle, +6 compteur, +7 palette) depuis la table
//    par carte 0x0601E46C ; 0x0601E3C6 (boucle d'image) copie à chaque pas 16 couleurs de 0x0601E7A8 + 32 x script[i] en VRAM
//    VDP1 0x05C77000 + 32 x palette. Barreaux de Bilan (021, palette 13, gris -> rouge), lumières de 009, 010, 043, 076...
//    La DS n'a pas de VDP1 : ces écritures arrivent ici. 0x0600D7A2 recopie toute la table B 0x060FE1E4 au chargement de la
//    carte : seules les palettes qui en diffèrent sont gardées (LUT_MAX, le moteur n'en anime que 4).
// 2. Décalage de couleur VDP2 de l'écran des sprites [vérifié : framebuffer VDP1 normal du dump ALERTE ROUGE, écran rouge] :
//    CLOFEN/CLOFSL bit 6 (SPCOEN/SPCOSL), COAx/COBx sur 9 bits signés, ajouté à chaque composante 8 bits puis borné (comme
//    vdp2_rendu.c decaler). Alerte rouge de 042, fondus 0x0600C8D6 (CLOFEN 0x7F). Sur Saturn il touche chaque point VDP1 ; ici
//    chaque couleur des palettes 16 couleurs, ce qui revient au même.
// Coût : rien tant que rien ne change ; sinon une palette par texture concernée, au retour vertical.
#include <nds.h>
#include <string.h>

#include "palettes.h"
#include "saturn_rt.h"
#include "salle.h"
#include "sprites.h"
#include "titre.h"

#define LUT_DEBUT 0x05C77000u
#define TABLE_B   0x060FE1E4u     // palettes de la carte (0x0600D7A2 les copie en VRAM VDP1)
#define LUT_MAX   8

static struct { u16 n1; u16 c[16]; } lut[LUT_MAX];   // palettes changées par le jeu, n1 = n° + 1 (0 : libre)
static u32 lut_b;                 // table B de ces palettes : une autre carte les fait oublier
static u32 sales[256 / 32];       // palettes animées à refaire en VRAM
static bool tout;                 // décalage changé : toutes les palettes du décor à refaire
static bool sprites_a_faire;      // décalage changé : palettes des sprites à refaire
static int curseur, a_faire;      // tourniquet du décor : prochaine texture du cache, textures restant à revoir (-1 : toutes)
static bool decal_actif;
static u32 decal_cle;             // décalage en cours (comparé à chaque retour vertical)
static u8 decal_table[3][32];     // composante 5 bits -> composante décalée (R, G, B)

static int lut_trouver(int n1) {
	for (int i = 0; i < LUT_MAX; i++)
		if (lut[i].n1 == n1)
			return i;
	return -1;
}

static u16 b_couleur(u32 b, int n, int k) {
	return rd16s(b + 32 * n + 2 * k) & 0x7FFF;
}

void palettes_lut_ecrire(uint32_t a, uint32_t v, int taille) {
	if (taille == 4) {
		palettes_lut_ecrire(a, v >> 16, 2);
		palettes_lut_ecrire(a + 2, v & 0xFFFF, 2);
		return;
	}
	if (taille != 2 || saturn_titre_actif)   // écran titre 506 : sa VRAM VDP1 n'est pas faite de palettes de carte
		return;
	u32 o = (a & 0x0FFFFFFFu) - LUT_DEBUT, b = rd32(TABLE_B);
	int n = o >> 5, k = (o >> 1) & 15;
	if (b - 0x06000000u >= 0x100000u)
		return;
	if (b != lut_b) {
		memset(lut, 0, sizeof(lut));
		lut_b = b;
	}
	v &= 0x7FFF;
	int i = lut_trouver(n + 1);
	if (i < 0) {
		if (v == b_couleur(b, n, k) || (i = lut_trouver(0)) < 0)
			return;
		lut[i].n1 = n + 1;
		for (int j = 0; j < 16; j++)
			lut[i].c[j] = b_couleur(b, n, j);
	}
	if (lut[i].c[k] == v)
		return;
	lut[i].c[k] = v;
	sales[n >> 5] |= 1u << (n & 31);
	a_faire = -1;
	for (int j = 0; j < 16; j++)   // revenue à la table B : place rendue
		if (lut[i].c[j] != b_couleur(b, n, j))
			return;
	lut[i].n1 = 0;
}

static u16 decaler(u16 c) {
	if (!decal_actif)
		return c & 0x7FFF;
	return decal_table[0][c & 31] | decal_table[1][c >> 5 & 31] << 5 | decal_table[2][c >> 10 & 31] << 10;
}

void palettes_decaler(const u16 *s, u16 *d) {
	for (int k = 0; k < 16; k++)
		d[k] = decaler(s[k]);
}

void palettes_salle(int n, const u16 *base, u16 *d) {
	int i = n >= 0 ? lut_trouver(n + 1) : -1;   // n < 0 : palette du jeu inconnue (autre carte), base seule
	u32 b = rd32(TABLE_B);
	for (int k = 0; k < 16; k++)
		d[k] = decaler(i >= 0 ? lut[i].c[k] : base ? base[k] : b_couleur(b, n, k));
	d[0] = 0;
}

#define REG(o) (saturn_vdp2_reg[o] << 8 | saturn_vdp2_reg[(o) + 1])

// Fondu par la luminosité des écrans (docs/fx_palettes.md « Référence des transitions »). Deux cas, tout le reste passe par les palettes :
// 1. Décalage gris sur tout l'écran : CLOFEN 0x7F, CLOFSL identique pour tous, R = G = B, quel que soit l'auteur (fondu 0x0600C8D6,
//    natifs de scripts 0x00281376, 0x00280F56...) : même décalage partout, la luminosité le rend.
// 2. COA G = B encore égal à la dernière valeur écrite par le fondu 0x0600C8D6 (palettes_fondu_ecrit, accroche du générateur), CLOFEN
//    0x7F ou 0x7E, R différent : filtre sous l'eau (0x0600C8B6 écrase COAR par 0x060FDD50 pendant le fondu), blanc tenu après le fondu,
//    éclair de combat 0x06027B48 / 0x06027BD2 qui garde le COA du fondu sous l'eau. Niveau tiré de G, *rouge = COAR (palettes).
//    Tout autre auteur de COAG / COAB (alarme 0x0027AD8A, natifs 0x00281362, 0x00282436, 0x0029E340, éclair hors de l'eau,
//    modules) change G ou B : plus de fondu, décalage par les palettes, comme sur Saturn.
// Niveau = |G| / 16 arrondi (COA -256..255 -> 0..16 : 8 par pas du jeu, donc un niveau DS tient 2 retours verticaux).
static int signe9(u32 v) { v &= 0x1FF; return v & 0x100 ? (int)v - 0x200 : (int)v; }
static volatile bool fondu_vu;      // le fondu 0x0600C8D6 a écrit au moins une fois
static volatile int fondu_v;        // dernière valeur de COA écrite par le fondu (-256..255)
// Pendant 0x0600C8B6 (main.c), l'accroche passe avant les écritures : un retour vertical (lum_irq) entre les deux voit encore la
// valeur d'avant dans les registres ; elle est acceptée jusqu'à palettes_fondu_fin.
static volatile bool fondu_en_cours;
static volatile int fondu_avant;
void palettes_fondu_ecrit(uint32_t v) {
	fondu_en_cours = true;
	fondu_avant = fondu_v;
	fondu_v = signe9(v);
	fondu_vu = true;
}
void palettes_fondu_fin(void) {
	fondu_en_cours = false;
}
static bool fondu_lire(int *niveau, int *rouge) {
	*rouge = 0;
	u32 en = REG(0x110) & 0x7F;
	if (titre_ecran_actif() || (en != 0x7F && en != 0x7E))
		return false;
	u32 sl = REG(0x112) & 0x7F;
	if (sl && sl != 0x7F)
		return false;
	int o = sl ? 0x11A : 0x114, c[3];
	for (int i = 0; i < 3; i++)
		c[i] = signe9(REG(o + 2 * i));
	if (c[1] != c[2])
		return false;
	if (en != 0x7F || c[0] != c[1]) {   // pas le cas 1 : seulement le COA du fondu (cas 2)
		if (sl || !fondu_vu || (c[1] != fondu_v && !(fondu_en_cours && c[1] == fondu_avant)))
			return false;
		if (c[0] != c[1])
			*rouge = c[0];
	}
	if (niveau) {
		int n = ((c[1] < 0 ? -c[1] : c[1]) * 16 + 128) >> 8;
		*niveau = c[1] < 0 ? -(n > 16 ? 16 : n) : (n > 16 ? 16 : n);
	}
	return true;
}
bool palettes_fondu(int *niveau) {
	int r;
	return fondu_lire(niveau, &r);
}
int palettes_fondu_rouge(void) {
	int r;
	return fondu_lire(NULL, &r) ? r : 0;
}

// Décalage de l'écran des sprites lu dans les registres VDP2 du jeu ; true s'il a changé.
static bool decal_lire(void) {
	u32 cle = 0;
	int rouge;
	bool f = fondu_lire(NULL, &rouge);
	if (REG(0x110) >> 6 & 1) {   // CLOFEN bit 6 : SPCOEN
		if (f)   // fondu 0x7F : luminosité des écrans ; seul le filtre sous l'eau (rouge fixe) reste aux palettes
			cle = (u32)rouge & 0x1FF;
		else {
			int o = (REG(0x112) >> 6 & 1) ? 0x11A : 0x114;  // CLOFSL bit 6 : COBx sinon COAx
			cle = (REG(o) & 0x1FF) | (REG(o + 2) & 0x1FF) << 9 | (REG(o + 4) & 0x1FF) << 18;
		}
	}
	#undef REG
	if (cle == decal_cle)
		return false;
	decal_cle = cle;
	decal_actif = cle != 0;
	for (int i = 0; i < 3; i++) {
		int d = (int)(cle >> (9 * i) & 0x1FF);
		d = d & 0x100 ? d - 0x200 : d;
		for (int c = 0; c < 32; c++) {
			int v = (c << 3) + d;
			decal_table[i][c] = (v < 0 ? 0 : v > 255 ? 255 : v) >> 3;
		}
	}
	return true;
}

// Avant salle_vblank et sprites_vblank : les textures envoyées dans ce retour vertical prennent le décalage de l'image en cours.
void palettes_lire(void) {
	if (decal_lire()) {
		tout = true;
		sprites_a_faire = true;
		a_faire = -1;   // toutes les textures du décor à revoir, à partir du curseur
	}
}

// Avant les copies de textures et de sprites (main.c). Sprites d'abord (une vingtaine de palettes au plus), puis le décor en tourniquet : on reprend où le retour vertical
// précédent s'est arrêté, et chaque texture est revue une fois après le dernier changement (un changement en cours de tour relance un
// tour complet depuis le curseur, sans repartir du début).
void palettes_vblank(void) {
	if (sprites_a_faire) {
		if (sprites_palettes_refaire())   // faux : fenêtre passée, tout refait au retour vertical suivant
			sprites_a_faire = false;
	}
	bool rien = !tout;
	for (int i = 0; i < 256 / 32 && rien; i++)
		rien = !sales[i];
	if (rien)
		return;
	int nb = SALLE_PALETTES;   // tourniquet sur les palettes du décor (partagées, salle.c)
	if (a_faire < 0 || a_faire > nb)
		a_faire = nb;
	if (curseur >= nb)
		curseur = 0;
	int faits = salle_palettes_refaire(curseur, a_faire, tout, sales);
	curseur = nb ? (curseur + faits) % nb : 0;
	a_faire -= faits;
	if (a_faire > 0)
		return;   // retour vertical trop court : la suite à l'image suivante
	tout = false;
	a_faire = 0;
	memset(sales, 0, sizeof(sales));
}
