// Fenêtre de texte du jeu sur l'écran du bas. La logique et la mise en page sont celles du jeu (PROGRAM.004), exécutées telles
// quelles ; dialogue.c reporte chaque écriture du jeu dans son bitmap directement dans la VRAM du bas (1 px = 1 px, sans copie en
// RAM, comme la Saturn qui n'a que le bitmap en RAM basse et sa copie en VRAM VDP2) et y ajoute la flèche de suite et le menu
// Oui/Non de la DS.
// Écrivains du bitmap 0x2D18CC [vérifié, désassemblage PROGRAM.004 : seuls appels, aucun bsr, seul littéral 0x2D18CC en 0x2966F8
// (création)] : 0x2A1470 (point : r4 bitmap, r5 x, r6 y, r7 couleur), 0x2A12F0 (effacement, appelé par 0x2A27CE),
// 0x2A1978 (défilement, appelé seulement par 0x2947D0).
// docs/dialogues.md, docs/fenetres.md
// Chaîne Saturn [vérifié, désassemblage PROGRAM.003/004] :
//  - A devant un objet : 0x0600FF54 -> 0x2A5FEC -> 0x2A5338(n°) ; scripts : PROGRAM.003 -> 0x0600C090 -> 0x06010042 -> 0x2A5338
//  - automate 0x2A5438 (chaque image) -> enveloppes 0x296908-0x296B4C (ouvrir, texte, commande, Oui/Non, fermer)
//    -> internes 0x2943xx-0x294Bxx : lettres et commandes 0x294330, chaque lettre tracée par 0x2A2CF0 dans le bitmap 0x2D01D8 ;
//  - gestionnaire 0x293B34 (milieu 0x293B56-0x293D78) : manette (0x2A6F62), attente de touche, Oui/Non, machine à écrire.
// Sur DS, une routine de PROGRAM.004 hors carnet est un appel vide (call_static : mode système seulement) : les internes appelés
// par les enveloppes sont exécutés ici en mode système (CALL_SYSTEME), comme dans le carnet.

#include <nds.h>
#include <string.h>

#include "carnet.h"
#include "dialogue.h"
#include "reglages_titrages.h"
#include "saturn_rt.h"
#include "titre.h"

void f_002A2CF0(void);   // routines traduites (saturn_logique.c) : trace une lettre dans la fenêtre r4
void f_002947D0(void);   // fait défiler le texte de la fenêtre r4 de r5 points
void f_002A1470(void);   // pose le point (r5, r6) de couleur r7 dans le bitmap r4
void f_002A12F0(void);   // efface le bitmap r4

#define ETAT    0x002D0000u   // octet : bit 0x40 = attente de touche, 0x80 = choix Oui/Non ; +0x18 : curseur (1 = Oui, 2 = Non)
#define ACTIF   0x002FB03Du   // octet : message ouvert (0x2A53B0 : 1, fin 0x2A5500 : 0)
#define ENFANT  A(0x002D01B0u)   // enfant de la liste NBG0 0x2D014C : fenêtre de texte (+18 bit 0x40 = montrée)
// Fenêtre de texte 0x2D020C [vérifié : dump VIANDE_MESSAGE, 0x2A2CF0, 0x2A2800, 0x2A28E4] : +0 x, +4 y, +0x20 épaisseur du contour
// (1 : 0x2A2800 -> 0x2A28E4 entoure chaque point), +0x28 police, +0x2C écart : après une lettre x += +0x2C + largeur tracée.
#define FENETRE A(0x002D020Cu)
#define POLICE_SCRIPT A(0x002A7788u)   // police normale 8 x 15 (Japon : 11 x 13) (+8 glyphes 0x2A7C8A, +C largeurs) ; petite : 0x2A779C
// Réglages DS de la police de script (choix d'Aru) : pas de contour (jeu : 1), écart après une lettre 1 (jeu : 3),
// espace 4 points (jeu : 8, commande 32 de 0x294330).
#define CONTOUR_DS REG_DIALOGUE_BORDURE_PX   // reglages/titrages.xml
#define ECART_DS REG_DIALOGUE_ESPACEMENT_PX
#define ESPACE_DS REG_DIALOGUE_ESPACE_PX
// Bitmap de la fenêtre (fenêtre +0x58) [vérifié : dump VIANDE_MESSAGE, 0x2A1470, 0x2942B8 -> 0x2A22A8] : +4 hauteur en cases (8),
// +8 largeur en points (320), +C hauteur en points (64), +20 données, +30 bit 0x40 = 8 bits par point. 4 bits par point, cases de
// 8 x 8 rangées par colonnes : case = (x / 8) * hauteur en cases + y / 8 ; 32 octets par case, 4 par ligne, point pair = 4 bits
// de poids fort. Couleur 15 = fond (0x8000 : mélangé par CCRNA = teinte WINDOW).
#define BITMAP  A(0x002D01D8u)
#define TRANSFERT_PAL A(0x002D0454u)   // +0 destination en CRAM (palette de la fenêtre, 0x29E35C : 16 couleurs de 0x2B60D0)
#define WINDOW  0x002FB006u         // OPTION > WINDOW (LIGHT / DARK) : 0..31 [vérifié 0x299BB8]

// Place sur l'écran du bas : bitmap du jeu en 1 = 1, décalé de 2 points à gauche (le nom commence en x = 4 dans le bitmap).
#define FH 80
#define FY (REG_DIALOGUE_Y - FH / 2)   // pivot central du bitmap 256 x 80 (reglages/titrages.xml)
#define BX (-2 + REG_DIALOGUE_X - 128)
#define BY (FY + 8)

#define C_FOND 15     // palette 0 du bas : entrée n = couleur n de la fenêtre, 15 = fond (teinte) ; 0 = fond de l'écran
#define C_TEXTE 2     // blanc de la fenêtre (0x77BD)

#define BITMAP_MAX (320 * 64 / 2)   // plus grand bitmap 4 bits recopié (fenêtre de texte : 320 x 64)

static u16 *gfx;
static uint32_t etat_vu = ~0u;
static bool montre;   // fenêtre affichée en VRAM
static bool sale;     // bitmap changé pendant que le titre ou le carnet avait l'écran du bas : recopie entière à la prochaine image

void dialogue_init(void) {
	videoSetModeSub(MODE_5_2D | DISPLAY_BG0_ACTIVE | DISPLAY_BG3_ACTIVE);
	int bg = bgInitSub(3, BgType_Bmp8, BgSize_B8_256x256, 4, 0);
	gfx = (u16 *)bgGetGfxPtr(bg);
	BG_PALETTE_SUB[0] = 0;   // fond de l'écran du bas : repris à chaque image du fond du haut (vdp2_rendu.c, fond_bas_poser)
	BG_PALETTE_SUB[C_FOND] = RGB15(0, 0, 0);
}

// Point (x, y) de l'écran du bas, BG3 8 bits par point : la VRAM ne prend pas d'écriture d'un octet, on écrit le mot de 16 bits.
static void pixel(int x, int y, int c) {
	if (x < 0 || x >= 256 || y < FY || y >= FY + FH)
		return;
	u16 *p = gfx + ((y << 8) + x) / 2;
	*p = (x & 1) ? (*p & 0x00FF) | (c << 8) : (*p & 0xFF00) | c;
}

// Bitmap de la fenêtre (4 bits par point) : pointeur dans la RAM Saturn et dimensions ; NULL si autre format [non vu].
static const ram8 *bitmap(uint32_t *hc, uint32_t *l, uint32_t *h) {
	*hc = rd32(BITMAP + 4);
	*l = rd32(BITMAP + 8);
	*h = rd32(BITMAP + 0xC);
	uint32_t n = *l * *h / 2;
	return (rd8(BITMAP + 0x30) & 0x40) || n > BITMAP_MAX ? 0 : saturn_bloc(rd32(BITMAP + 0x20), n);
}

// Couleur du point (bx, by) du bitmap du jeu sur l'écran du bas (0 et 15 : fond de la fenêtre).
static int couleur(const ram8 *b, uint32_t hc, int bx, int by) {
	u8 o = RAM_O8(b + ((bx >> 3) * hc + (by >> 3)) * 32 + (by & 7) * 4 + (bx & 7) / 2);
	u8 c = (bx & 1) ? o & 15 : o >> 4;
	return (c == 0 || c == 15) ? C_FOND : c;
}

static bool ecran_pris(void) {   // titre : palette du bas = DS.png ; carnet : il prend l'écran du bas
	return titre_ecran_actif() || carnet_ouvert();
}

// Zone de la fenêtre remplie de la couleur c (0 : fenêtre cachée, fond de l'écran).
static void remplir(int c) {
	u16 v = c | c << 8;
	for (int i = FY * 128; i < (FY + FH) * 128; i++)
		gfx[i] = v;
}

// --- Flèche de suite et menu Oui/Non de la DS (le jeu les place hors des 256 points) ---
static int avance(uint32_t c) {   // police de script, mêmes réglages que le texte
	if (c == ' ')
		return ESPACE_DS;
	if (c < 0x21 || c > 0x83)
		return 0;
	return rd8(rd32(POLICE_SCRIPT + 0xC) + c - 0x21) + ECART_DS;
}

// Glyphes de la police : largeur x hauteur points (police +0 : largeur << 16 | hauteur) à la suite, bit à bit depuis le n° 0x21
// (+8) : 8 x 15 aux disques USA et européen (un octet par ligne), 11 x 13 au disque japonais [vérifié : police 0x2A7908 du
// démarrage japonais, glyphes はいえ dessinés hors DS].
static void ascii(int x, int y, const char *s, int col) {
	uint32_t taille = rd32(POLICE_SCRIPT), l = taille >> 16, h = taille & 0xFFFFu, g0 = rd32(POLICE_SCRIPT + 8);
	for (; *s; s++) {
		uint32_t c = (uint8_t)*s;
		if (c >= 0x21 && c <= 0x83) {
			uint32_t b = (c - 0x21) * l * h;   // premier bit du glyphe
			for (uint32_t j = 0; j < h; j++)
				for (uint32_t i = 0; i < l; i++, b++)
					if (rd8(g0 + (b >> 3)) & (0x80 >> (b & 7)))
						pixel(x + (int)i, y + (int)j, col);
		}
		x += avance(c);
	}
}

// Mot du choix du jeu (« Yes », « No » ; はい, いいえ du disque japonais ; ceux de l'ISO traduite) : chaîne que 0x294B94 trace, en
// codes de la police sur 16 bits finie par 0xFFFF, dont l'adresse est le littéral l (0x294C10 : oui, 0x294C18 : non)
// [vérifié : désassemblage PROGRAM.004 USA 0x294BE2 / 0x294BEE, 0x2B7618 « Yes », 0x2B7620 « No » ; japonais 0x294D1E / 0x294D2A].
// ISO traduite : DSTrad réécrit les mots et, s'ils ne tiennent pas en place, les déplace en fin des banques de messages
// (0x2B9000-0x2CFFFF) et réécrit ces littéraux [vérifié : PROGRAM.004 de l'ISO traduite, *0x294C10 = 0x2CFF18 « Oui »].
static void mot_du_jeu(int x, int y, uint32_t l) {
	char s[16];
	uint32_t a = rd32(l);
	int n = 0;
	for (; n < 15 && (rd16s(a + 2 * n) & 0xFFFFu) != 0xFFFFu; n++)
		s[n] = (char)rd16s(a + 2 * n);
	s[n] = 0;
	ascii(x, y, s, C_TEXTE);
}

static void fleche(int x, int y) {   // triangle vers le bas (9 x 5)
	for (int k = 0; k < 5; k++)
		for (int dx = k; dx < 9 - k; dx++)
			pixel(x + dx, y + k, C_TEXTE);
}

// --- Accroches dans le code généré (CALL_F, saturn_rt.h) : lettre 0x2A2CF0 et défilement du texte 0x2947D0 ---
static bool sans_attente;   // pendant le défilement 0x2947D0 : ni composition (0x2942B8) ni attente d'image (0x2941C4)
static int32_t x_fin, y_fin = -1;   // position du jeu après la dernière lettre de la fenêtre de texte

// Lettre r5 dans la fenêtre r4. Police de script de la fenêtre de texte : réglages DS posés dans la fenêtre avant le tracé
// (contour, écart), et chaque espace du jeu (commande 32 de 0x294330 : x += 8, sans tracé) ramené à ESPACE_DS : x est reculé
// avant la lettre qui le suit (même ligne, x avancé d'un multiple de 8 depuis la lettre d'avant).
static void lettre(void) {
	uint32_t w = R[4];
	bool script = w == FENETRE && rd32(w + 0x28) == POLICE_SCRIPT && !saturn_titre_actif;   // écran titre : inchangé
	// « Yes » / « No » du choix : menu de la DS à la place (dialogue_image). 0x294B94 pose le bit 0x80 de 0x2D0000 avant de les
	// tracer [vérifié : désassemblage] : test valable en jeu comme sur les écrans du système (slots de l'oiseau : 0x294B94 appelé
	// directement, sans dialogue_service : Yes/No en double). Écran titre : inchangé.
	if (w == FENETRE && (rd8(ETAT) & 0x80) && !saturn_titre_actif)
		return;
	if (script) {
		wr32(w + 0x20, CONTOUR_DS);
		wr32(w + 0x2C, ECART_DS);
		int32_t x = rd32(w), y = rd32(w + 4), d = x - x_fin;
		if (y == y_fin && d > 0 && d % 8 == 0)
			wr32(w, x - d / 8 * (8 - ESPACE_DS));
	}
	f_002A2CF0();
	if (script) {
		x_fin = rd32(w);
		y_fin = rd32(w + 4);
	}
}

static void recopier(void);

// Le bitmap de la fenêtre a changé : rien si elle n'est pas affichée (recopie entière à l'affichage), à refaire si le titre ou le
// carnet a l'écran du bas ; sinon true (écrire en VRAM maintenant).
static bool a_reporter(uint32_t w) {
	if (w != BITMAP || !montre)
		return false;
	if (ecran_pris()) {
		sale = true;
		return false;
	}
	return true;
}

// Point posé par le jeu (0x2A1470) : le même point, relu dans le bitmap du jeu, écrit en VRAM.
static void point(void) {
	uint32_t w = R[4];
	int32_t x = R[5], y = R[6];
	f_002A1470();
	uint32_t hc, l, h;
	const ram8 *b;
	if (!a_reporter(w) || !(b = bitmap(&hc, &l, &h)) || x < 0 || y < 0 || x >= (int32_t)l || y >= (int32_t)h)
		return;
	pixel(x + BX, y + BY, couleur(b, hc, x, y));
}

bool dialogue_appel(uint32_t a) {
	switch (a) {
	case A(0x002A2CF0u):
		lettre();
		return true;
	case A(0x002A1470u):
		point();
		return true;
	case A(0x002A12F0u): {   // effacement : fenêtre recopiée entière
		uint32_t w = R[4];
		f_002A12F0();
		if (a_reporter(w))
			recopier();
		return true;
	}
	case A(0x002947D0u):   // défilement du texte (r5 points, pas de *0x2A71FC par image) : instantané sur DS (choix d'Aru), sinon le
		sans_attente = true;   // jeu rend la main au milieu de son image et l'écran du haut est affiché incomplet
		f_002947D0();
		sans_attente = false;
		if (a_reporter(BITMAP))   // 0x2A1978 a décalé tout le bitmap : une recopie entière
			recopier();
		return true;
	case A(0x002942B8u):
	case A(0x002941C4u):
		return sans_attente;   // pendant le défilement : sautés ; sinon appel normal
	}
	return false;
}

// --- Services : internes de la fenêtre appelés hors carnet ---

bool dialogue_service(uint32_t a) {
	switch (a) {
	case A(0x00294B94u):   // 0x296B30 : choix Oui/Non (ses « Yes » / « No » sont sautés par lettre())
	// appelés par les enveloppes 0x296908-0x296B4C (traduites, exécutées en jeu) [vérifié : désassemblage]
	case A(0x002A12B0u):   // 0x296908 (ouvrir) : rectangle de l'enfant
	case A(0x0029E35Cu):   // 0x296908 : palette de la fenêtre vers le transfert 0x2D0454
	case A(0x00293AB4u):   // 0x296908 : 0x2D0001 bit 0x40
	case A(0x002A66FAu):   // 0x296908 / 0x296968 : lignes de la liste NBG0 à refaire
	case A(0x00294320u):   // 0x29699C : effacement
	case A(0x002A27CEu):   // 0x29699C : effacement du bitmap
	case A(0x00294330u):   // 0x296A28 : lettre ou commande (table 0x294388 : nom, ouvrir, attente de touche...)
	case A(0x00294828u):   // suite de lettres / commandes
	case A(0x00294864u):   // chaîne terminée par -1
	case A(0x0029489Cu):   // nom d'objet {03}
	case A(0x002948F0u):   // nom (table 0x2B6704)
	case A(0x002949C8u):   // nombre {09}
	case A(0x00294A20u):
	case A(0x00294A88u):   // 0x296AF8 : texte n° (0x8000 | n) de la banque
	case A(0x00294AF0u):
	case A(0x00296968u):   // fermer (vecteur 0x292080 ; aussi 0x0600DF5C, « Picked up » gardé jusqu'à la fin du jingle)
	// appelés par l'automate 0x2A5438 autour des écrans du système : une image de la fenêtre (gestionnaire, composition, attente)
	case A(0x00294164u):
	case A(0x0029419Cu):
		CALL_SYSTEME(a);
		return true;
	case A(0x002A67D8u):   // r0 = r4 << r5 (0 si r5 > 31) : décalage de la bibliothèque C (saut calculé dans une table d'octets)
		R[0] = R[5] > 31 ? 0 : R[4] << R[5];
		return true;
	case A(0x002A1060u):   // attente de la fin d'une lecture CD (vecteur 0x06002044) : lectures synchrones sur DS
		R[0] = 1;
		return true;
	}
	return false;
}

bool dialogue_actif(void) {
	return rd8(ACTIF) & 1;
}

// --- Affichage : bitmap du jeu en 1 = 1, écrit directement en VRAM ---

// Toute la fenêtre : bitmap du jeu, puis flèche de suite ou menu Oui/Non de la DS selon l'état.
static void recopier(void) {
	uint32_t hc, l, h;
	const ram8 *b = bitmap(&hc, &l, &h);
	if (!b)
		return;
	for (int y = FY; y < FY + FH; y++) {
		int by = y - BY;
		u16 *ligne = gfx + y * 128;
		for (int x = 0; x < 256; x += 2) {
			int c[2];
			for (int k = 0; k < 2; k++) {
				int bx = x + k - BX;
				c[k] = by >= 0 && by < (int)h && bx >= 0 && bx < (int)l ? couleur(b, hc, bx, by) : C_FOND;
			}
			ligne[x / 2] = c[0] | c[1] << 8;
		}
	}
	uint32_t etat = (rd8(ETAT) & 0xC0) | rd32(ETAT + 0x18) << 8;
	if (etat & 0x80) {   // choix Oui/Non (0x294B94) : menu de la DS, curseur du jeu (+0x18 : 1 = Oui)
		int y = FY + FH - 20;
		mot_du_jeu(150, y, A(0x00294C10u));
		mot_du_jeu(200, y, A(0x00294C18u));
		int cx = (etat >> 8) == 1 ? 140 : 190;
		for (int k = 0; k < 4; k++)
			for (int j = k; j < 8 - k; j++)
				pixel(cx + k, y + 3 + j, C_TEXTE);
	} else if (etat & 0x40)   // attente de touche : flèche de suite
		fleche(256 - 16, FY + FH - 9);
	etat_vu = etat;
}

void dialogue_image(void) {
	if (ecran_pris())
		return;
	int niveau = rd8(WINDOW) & 31;   // Saturn : fond de la fenêtre (couleur 15, noir, bit 15) mélangé à ce qu'il y a derrière par CCRNA :
	u16 f = BG_PALETTE_SUB[0];       // le noir pèse (31 - n) / 32, l'image derrière (n + 1) / 32 (même formule que vdp2_rendu.c, pal_tables).
	BG_PALETTE_SUB[C_FOND] = ((f & 31) * (niveau + 1) >> 5) | ((f >> 5 & 31) * (niveau + 1) >> 5) << 5 | ((f >> 10 & 31) * (niveau + 1) >> 5) << 10;   // derrière : le fond de l'écran
	bool m = (rd8(ENFANT + 0x18) & 0x40) != 0;
	if (!m) {
		if (montre) {
			remplir(0);
			montre = false;
		}
		return;
	}
	uint32_t hc, l, h;
	if (!bitmap(&hc, &l, &h))
		return;   // autre format [non vu] : rien
	uint32_t cram = rd32(TRANSFERT_PAL);
	for (int i = 1; i < 15; i++)
		BG_PALETTE_SUB[i] = rd16s(cram + 2 * i) & 0x7FFF;   // CRAM Saturn : R bits 0-4, V 5-9, B 10-14, comme la DS
	uint32_t etat = (rd8(ETAT) & 0xC0) | rd32(ETAT + 0x18) << 8;
	if (!montre || sale || etat != etat_vu) {   // apparition, retour du titre ou du carnet, flèche ou Oui/Non changé
		recopier();
		montre = true;
		sale = false;
	}
}
