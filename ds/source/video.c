// Vidéo du jeu (PROGRAM.513) jouée à la place des lecteurs PROGRAM.512 / 531 (service 0x06002F90, saturn_rt.c). docs/video.md
// Fichiers : outils/video/exporter_video.py -> nitro:/video/513.vid (trames Cinepak telles quelles) et 513.cda (son mono, joué
// par le lecteur de piste CD de son.c, qui donne aussi l'horloge des images).
// Image : fond 3 de l'écran principal en bitmap 16 bits dans la banque D (fond VDP2, reconverti en entier ensuite :
// vdp2_rendu_video) ; 300 x 144 ramené à 256 x 123 au plus proche, centré. Chaque trame est décodée juste après un retour
// vertical : le balayage est sous l'image, il ne la rattrape pas avant la fin (pas de déchirure, un seul tampon).
#include <nds.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "video.h"
#include "son.h"
#include "saturn_rt.h"
#include "adresses_disque.h"
#include "vdp2_rendu.h"

#define BANDES 2                                   // bandes Cinepak suivies (la vidéo du jeu en a une)
#define LARGEUR_DS 256
static u16 *const ecran = (u16 *)0x06020000;      // VRAM_D en fond principal (vdp2_rendu.c) : bitmap 256 x 256 16 bits

static u16 v4[BANDES][256][4], v1[BANDES][256][4];   // livres de codes en RGB15 (bit 15 posé : opaque)
static u16 col_debut[128], lig_debut[64];        // par colonne / rangée de blocs 4 x 4 : 1re colonne / rangée de l'écran
static u8 col_n[128], lig_n[64];                  // et leur nombre
static u8 col_sous[LARGEUR_DS], lig_sous[LARGEUR_DS];   // position dans le bloc (0-3) de chaque colonne / rangée de l'écran
static int larg, haut, dl, dh;                    // source ; image à l'écran

static inline int borne(int x) { return x < 0 ? 0 : x > 255 ? 255 : x; }

// Entrée de livre : Y0-Y3 puis U, V signés (absents en gris) ; r = y + 2v, g = y - u/2 - v, b = y + 2u.
static void entree(u16 *e, const u8 *p, bool gris) {
	int u = gris ? 0 : (s8)p[4], v = gris ? 0 : (s8)p[5];
	for (int i = 0; i < 4; i++) {
		int y = p[i];
		e[i] = 0x8000 | (borne(y + 2 * v) >> 3) | (borne(y - (u >> 1) - v) >> 3) << 5 | (borne(y + 2 * u) >> 3) << 10;
	}
}

static void livre(u16 (*l)[4], u8 type, const u8 *p, const u8 *fin) {
	bool gris = type & 4, partiel = type & 1;
	int t = gris ? 4 : 6;
	u32 m = 0, bits = 0;
	for (int i = 0; i < 256; i++) {
		if (partiel) {
			if (!bits) {
				if (p + 4 > fin)
					return;
				m = p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3];
				p += 4;
				bits = 32;
			}
			bits--;
			if (!(m >> bits & 1))
				continue;
		}
		if (p + t > fin)
			return;
		entree(l[i], p, gris);
		p += t;
	}
}

// Blocs d'une bande : 0x30 (1 bit par bloc : v4 ou v1), 0x31 (1 bit : bloc changé, puis 1 bit : v4), 0x32 (tous v1).
static void blocs(int b, u8 type, const u8 *p, const u8 *fin, int y0, int h) {
	u32 m = 0, bits = 0;
#define BIT_SUIVANT() (bits ? (m >> --bits) & 1 : (p + 4 <= fin ? (m = p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3], p += 4, bits = 31, m >> 31) : 0))
	for (int by = y0 >> 2; by < (y0 + h) >> 2 && by < 64; by++) {
		int r0 = lig_debut[by], rn = lig_n[by];
		for (int bx = 0; bx < (larg >> 2); bx++) {
			if (p >= fin && !bits)
				return;
			bool quatre;
			if (type == 0x31) {
				if (!BIT_SUIVANT())
					continue;
				quatre = BIT_SUIVANT();
			} else
				quatre = type == 0x30 ? BIT_SUIVANT() : false;
			int c0 = col_debut[bx], cn = col_n[bx];
			if (quatre) {
				if (p + 4 > fin)
					return;
				const u16 *e[4] = {v4[b][p[0]], v4[b][p[1]], v4[b][p[2]], v4[b][p[3]]};
				p += 4;
				for (int r = 0; r < rn; r++) {
					int sy = lig_sous[r0 + r];
					u16 *d = ecran + (r0 + r) * 256 + c0;
					for (int c = 0; c < cn; c++) {
						int sx = col_sous[c0 + c];
						d[c] = e[(sy >> 1) * 2 + (sx >> 1)][(sy & 1) * 2 + (sx & 1)];
					}
				}
			} else {
				if (p + 1 > fin)
					return;
				const u16 *e = v1[b][*p++];
				for (int r = 0; r < rn; r++) {
					int sy = lig_sous[r0 + r];
					u16 *d = ecran + (r0 + r) * 256 + c0;
					for (int c = 0; c < cn; c++)
						d[c] = e[(sy >> 1) * 2 + (col_sous[c0 + c] >> 1)];
				}
			}
		}
	}
#undef BIT_SUIVANT
}

static void trame(const u8 *d, u32 n) {
	const u8 *fin = d + n;
	if (n < 12)
		return;
	u8 drapeaux = d[0];
	int nb = d[8] << 8 | d[9];
	const u8 *p = d + 10;
	if (*p != 0x10 && *p != 0x11)   // FILM de la Saturn : 2 octets entre l'en-tête de trame et la 1re bande
		p += 2;
	int y0 = 0;
	for (int b = 0; b < nb && b < BANDES && p + 12 <= fin; b++) {
		u32 lb = p[2] << 8 | p[3];
		int t = p[4] << 8 | p[5], bas = p[8] << 8 | p[9];
		int h = bas > t ? bas - t : bas;
		if (b > 0 && !(drapeaux & 1)) {   // livres de la bande précédente
			memcpy(v4[b], v4[b - 1], sizeof v4[b]);
			memcpy(v1[b], v1[b - 1], sizeof v1[b]);
		}
		const u8 *q = p + 12, *qf = p + lb < fin ? p + lb : fin;
		while (q + 4 <= qf) {
			u8 id = q[0];
			u32 lm = q[1] << 16 | q[2] << 8 | q[3];
			if (lm < 4)
				break;
			const u8 *c = q + 4, *cf = q + lm < qf ? q + lm : qf;
			if (id >= 0x20 && id <= 0x27)
				livre(id & 2 ? v1[b] : v4[b], id, c, cf);
			else if (id >= 0x30 && id <= 0x32)
				blocs(b, id, c, cf, y0, h);
			q += lm;
		}
		y0 += h;
		p += lb;
	}
}

// Correspondance écran -> source, au plus proche : colonne x de l'écran = colonne x * larg / dl de la source.
static void echelle(void) {
	dl = larg > LARGEUR_DS ? LARGEUR_DS : larg;
	dh = haut * dl / larg;
	memset(col_n, 0, sizeof col_n);
	memset(lig_n, 0, sizeof lig_n);
	for (int x = 0; x < dl; x++) {
		int s = x * larg / dl, b = s >> 2;
		if (!col_n[b]++)
			col_debut[b] = x;
		col_sous[x] = s & 3;
	}
	for (int y = 0; y < dh; y++) {
		int s = y * larg / dl, b = s >> 2;
		if (!lig_n[b]++)
			lig_debut[b] = y;
		lig_sous[y] = s & 3;
	}
}

bool video_jouer(const char *chemin, const char *son_chemin) {
	FILE *f = fopen(chemin, "rb");
	if (!f)
		return false;
	u8 e[16];
	u8 *tampon = NULL;
	if (fread(e, 1, 16, f) != 16 || memcmp(e, "VID1", 4)) {
		fclose(f);
		return false;
	}
	larg = e[4] | e[5] << 8;
	haut = e[6] | e[7] << 8;
	u32 nb = e[8] | e[9] << 8 | e[10] << 16 | (u32)e[11] << 24, plus = e[12] | e[13] << 8 | e[14] << 16 | (u32)e[15] << 24;
	if (!larg || larg > 4 * 128 || haut > 4 * 64 || !(tampon = malloc(plus))) {
		fclose(f);
		return false;
	}
	echelle();
	// Start passe la vidéo si *0x06002084 == 0 (lecteur 0x0603013C)
	bool passable = rd32(A(0x06002084u)) == 0;

	// écran principal : bitmap seul, fond noir ; écran du bas éteint
	u32 dispcnt = REG_DISPCNT;
	u16 bg3cnt = REG_BG3CNT, bldcnt = REG_BLDCNT, fond = BG_PALETTE[0];
	vdp2_rendu_video(true);
	setBrightness(3, -16);
	dmaFillWords(0, ecran, 128 * 1024);
	memset(v4, 0, sizeof v4);
	memset(v1, 0, sizeof v1);
	BG_PALETTE[0] = 0;
	REG_BLDCNT = 0;
	REG_BG3CNT = BG_BMP16_256x256 | BG_BMP_BASE(8) | BG_PRIORITY(0);
	REG_BG3PA = 256;
	REG_BG3PB = 0;
	REG_BG3PC = 0;
	REG_BG3PD = 256;
	REG_BG3X = -(((LARGEUR_DS - dl) / 2) << 8);
	REG_BG3Y = -(((192 - dh) / 2) << 8);
	REG_DISPCNT = MODE_5_2D | DISPLAY_BG3_ACTIVE;
	setBrightness(1, 0);

	bool son = son_flux_jouer(son_chemin);
	u32 v0 = vdp2_retours, start = keypadGetState() & KEY_START;
	for (u32 k = 0; k < nb; k++) {
		u32 t[2];
		if (fread(t, 4, 2, f) != 2 || t[0] > plus || fread(tampon, 1, t[0], f) != t[0])
			break;
		// instant de la trame (1/600 s) : échantillons joués (22 049 Hz, son.c), sinon retours verticaux (60 Hz) ; décodée juste
		// après un retour vertical
		bool fini = false;
		for (;;) {
			swiWaitForVBlank();
			son_cd_avancer();
			u32 s = keypadGetState() & KEY_START;
			if (passable && s && !start)
				fini = true;
			start = s;
			u32 lu = son ? son_flux_lu() : 0;
			if (son && !lu && k)   // son fini avant les images
				son = false;
			if (fini || (son ? (u64)lu * 600 >= (u64)t[1] * 22049 : (vdp2_retours - v0) * 10 >= t[1]))
				break;
		}
		if (fini)
			break;
		trame(tampon, t[0]);
	}
	// fin : noir, écran rendu au jeu, ouvert depuis le noir en 16 retours (un fondu du jeu passe devant : vdp2_rendu.c)
	swiWaitForVBlank();
	vdp2_rendu_noir_chargement();
	son_cd_arreter();
	free(tampon);
	fclose(f);
	dmaFillWords(0, ecran, 128 * 1024);
	REG_BG3CNT = bg3cnt;
	REG_BLDCNT = bldcnt;
	BG_PALETTE[0] = fond;
	REG_DISPCNT = dispcnt;
	vdp2_rendu_video(false);
	vdp2_rendu_ouverture();
	return true;
}
