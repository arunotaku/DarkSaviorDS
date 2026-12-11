// Liste VDP1 de l'image (liste_vdp1.h), écrite depuis ce que fait le jeu : mêmes commandes, mêmes clés, même ordre que la liste du
// VDP1, au bit près [vérifié hors DS : 120 captures de Ymir prises entre deux images, liste recalculée depuis la RAM de la capture
// et comparée à celle du jeu (coins, mode, texture, Gouraud, clés, liens du tri) ; les autres captures sont prises en pleine image
// (début de liste identique, tri pas encore fait) ou pendant une transition (caméra changée depuis l'image)].
//
// Projection d'un objet (maître 0x06013E7A / 0x06017518, esclave 0x060140F4 / 0x060176C0), matrice M 0x060DE014 (9 x 16.16), oeil
// 0x060DE038, table r 0x06014514 (65536 x focale / Z, refaite par 0x0600DD1E). d = position (+0, +2, +4) - oeil.
//  - indexé (+9 bit 1 à 0) : +0x18 = trois tables [n][n valeurs s8] (x, y, z) ; l'esclave saute les trois du 1er maillage et
//    rejette si n(x) = 0. Chaque valeur v d'un axe donne ses 3 produits M x (4 v + d) (mul.l : 32 bits bas) ; sommet = somme d'un
//    produit de chaque axe, X = Xx + Yx + Zx, Y = Xy + Yy + Zy, Z = Xz - Yz + Zz. Sommets en +0x10 : [n][(ix, iy, iz) décalages en
//    octets dans les tables (12 par valeur)] ; le sommet 0 est le centre (1res valeurs), l'esclave lit la liste après 2 + 6 n1.
//  - direct (bit 1) : sommets [n][x, y, z s16] en +0x10 (esclave : après 2 + 6 n1), M x (v + d) ; sommet 0 = centre.
//  - point : Zi = Z >> 16 (s16), hors de 1..0xBFF : marqué (Z = 0x8000) ; x = mach(X r[Zi]), y = -mach(Y r[Zi]). Centre hors de la
//    fenêtre ]-368, 368[ x ]-312, 376[ : objet rejeté (T = 1). Sommets : fenêtre ]-1024, 1023[ (indexé) ou celle du centre (direct).
// Faces (0x06019020) : +0x1C = [s16 décalage du 2e maillage][faces du 1er], face de 8 octets [attr][s0 s1 s2 s3][+6][+7], dernière
// face : attr bit 15 ; 2e maillage : 1er octet 0xFF = aucune face. Coins A = s0, B = s3, C = s2, D = s1. Rejets dans l'ordre : Z <= 0
// de s0, s1, s2 ; dos de face (produit en croix de A, D, C, signe inversé par attr bit 14 ; pas de test si attr bit 13) ; Z <= 0 de
// s3 ; les 4 coins du même côté hors de l'écran (x >= 176 ou <= -176, y >= 120, y <= -120). Texture attr & 0x1FF, remplacée par
// l'image courante d'une animation 0x060FE0E4 dont elle est la base. Clé (0x06019254) selon attr bits 10-11 : moyenne, plus grand
// ou plus petit des 4 Z, ou 0xBFF ; >= 0xC00 : face sautée. Gouraud : table 0x060195A8 (ou 0x060197A8 si *0x060FDC56) + sous-table
// (+6 & 0xC0) x 2, entrée (Z + 8) >> 6 de chaque coin ; les 4 neutres (0x4210) : Gouraud coupé (PMOD bit 2).
// Tri (0x0600DDDC) : clé décroissante ; à clé égale, commandes du maître dans l'ordre d'écriture, puis celles de l'esclave.
#include <string.h>

#if defined(ARM9)
#include <nds.h>
#include "sprites.h"
#else   // harnais du PC (outils/diagnostic/verifier_routines.py)
#include <stdint.h>
typedef int8_t s8; typedef int16_t s16; typedef int32_t s32; typedef int64_t s64;
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32;
#endif
#include "saturn_rt.h"
#include "liste_vdp1.h"

#define CAM_MATRICE 0x060DE014u
#define CAM_OEIL    0x060DE038u
#define OBJETS      0x060DEF00u
#define DECOR       0x060E4F00u
#define CURSEUR_A   0x060FE170u   // commande suivante du maître
#define CURSEUR_B   0x060FE1D4u   // clé suivante du maître
#define CLES_MAITRE 0x060DE100u
#define FILE_FX     0x060E8F00u
#define ANIMATIONS  0x060FE0E4u   // 4 x [base][courante][nombre][délai][compteur]
#define GOURAUD_SEL 0x060FDC56u
#define DESC_ZMAX   0xBFFu
#define MARQUE      ((s16)0x8000)

LvCmd lv_cmd[LV_MAX];
#if defined(ARM9)
FxEntree lv_fx[LV_FX_MAX];   // effets de la liste (rendu.c)
#endif
u16 lv_ordre[LV_MAX];
int lv_nb;
u32 lv_image;

static s32 M[9], oeil[3];
static const ram8 *recip, *gour;   // table r et table de Gouraud de l'image
// Mémoire rapide (DTCM, hors du cache de données de 4 Ko) : points projetés d'un objet, lus aussitôt par faces() (maître 0x060DE700
// et esclave 0x060F6500 sur Saturn ; un seul tampon suffit ici), et produits par valeur d'axe des tables de 64 valeurs au plus
// (cas courant ; jusqu'à 256 dans quelques salles, GAME OVER : tables en RAM principale).
#if defined(ARM9)
#define LV_DTCM __attribute__((section(".dtcm.liste")))
#else
#define LV_DTCM
#endif
#define AXE_RAPIDE 64
LV_DTCM static s16 pts[256][3];
LV_DTCM static s32 tx_r[3 * AXE_RAPIDE], ty_r[3 * AXE_RAPIDE], tz_r[3 * AXE_RAPIDE];
static s32 tx_l[3 * 256], ty_l[3 * 256], tz_l[3 * 256];
static int nm, ns;                 // places prises (curseurs du jeu) : maître, esclave
static int nfx;
static bool pret;                  // tables r et Gouraud lisibles (lv_debut)
static u32 cmd_base;               // *0x060FE170 au début de 0x06018E1C
static s32 anim_b[4], anim_c[4], anim_b0;

// Boucles chaudes (projection, faces, tri) en ARM dans l'ITCM : ~5 ms par image de logique en RAM principale (profil de 016_01).
#if defined(ARM9)
#define LV_ITCM __attribute__((section(".itcm.liste"), noinline))
#else
#define LV_ITCM
#endif

#define MUL(a, b) ((s32)((u32)(a) * (u32)(b)))
static inline s32 mach(s32 a, s32 b) { return (s32)(((s64)a * b) >> 32); }

void lv_debut(void) {
	for (int k = 0; k < 9; k++)
		M[k] = (s32)rd32(CAM_MATRICE + 4 * k);
	for (int k = 0; k < 3; k++)
		oeil[k] = (s16)rd16s(CAM_OEIL + 2 * k);
	recip = saturn_bloc(A(0x06014514u), 4 * 0xC00);
	gour = saturn_bloc(rd8(GOURAUD_SEL) ? A(0x060197A8u) : A(0x060195A8u), 0x200);
	anim_b0 = (s16)rd16s(ANIMATIONS);
	for (int k = 0; k < 4; k++) {
		anim_b[k] = (s16)rd16s(ANIMATIONS + 8 * k);
		anim_c[k] = (s16)rd16s(ANIMATIONS + 8 * k + 2);
	}
	cmd_base = rd32(CURSEUR_A);
	nm = ns = nfx = 0;
	pret = recip && gour;   // tables du jeu lisibles (jamais vu autrement) : sinon aucune face ce tour
	lv_nb = 0;
}

// Point (X, Y, Z) projeté dans t[i] ; fenêtre du centre (f = 1) ou des sommets (f = 0). Faux : hors fenêtre ou Z hors de 1..0xBFF.
static inline bool point(s16 *t, s32 X, s32 Y, s32 Z, bool f) {
	const s32 zi = (s16)((u32)Z >> 16);
	if ((u32)(zi - 1) >= DESC_ZMAX) {
		t[2] = MARQUE;
		return false;
	}
	t[2] = (s16)zi;
	const s32 r = (s32)RAM_L32A(recip + 4 * zi);
	const s16 x = (s16)mach(X, r), y = (s16)-mach(Y, r);
	t[0] = x;
	t[1] = y;
	if (f ? (-368 >= x || x >= 368 || -312 >= y || y >= 376) : (-1024 >= x || x >= 1023 || -1024 >= y || y >= 1023))
		return false;
	return true;
}

// Projection indexée. Vrai : objet rejeté.
LV_ITCM static bool proj_indexe(const ram8 *ob, s16 (*pb)[3], bool esclave) {
	u32 t = RAM_L32A(ob + 0x18);
	const ram8 *h = saturn_bloc(t, (esclave ? 6 : 3) * 257);   // tables (n puis n valeurs, trois axes ; esclave : six), au plus
	if (h && esclave)
		for (int k = 0; k < 3; k++) {
			const u32 n = RAM_O8(h);
			t += 1 + n;
			h += 1 + n;
		}
	else if (esclave)
		for (int k = 0; k < 3; k++)
			t += 1 + rd8(t);
	u32 nx, ny, nz;
	if (h) {
		nx = RAM_O8(h);
		ny = RAM_O8(h + 1 + nx);
		nz = RAM_O8(h + 2 + nx + ny);
	} else {
		nx = rd8(t);
		ny = rd8(t + 1 + nx);
		nz = rd8(t + 2 + nx + ny);
	}
	if (esclave && !nx) {
		pb[0][2] = MARQUE;
		return true;
	}
	const ram8 *a = h ? h : saturn_bloc(t, 4 + nx + ny + nz);   // 1re valeur de chaque axe lue même si n = 0, comme le jeu
	if (!a) {
		pb[0][2] = MARQUE;
		return true;
	}
	const ram8 *ax = a + 1, *ay = a + 2 + nx, *az = a + 3 + nx + ny;
	const bool rapide = nx <= AXE_RAPIDE && ny <= AXE_RAPIDE && nz <= AXE_RAPIDE;
	s32 *const TX = rapide ? tx_r : tx_l, *const TY = rapide ? ty_r : ty_l, *const TZ = rapide ? tz_r : tz_l;
	const s32 dx = (s16)RAM_L16A(ob) - oeil[0], dy = (s16)RAM_L16A(ob + 2) - oeil[1], dz = (s16)RAM_L16A(ob + 4) - oeil[2];
	s32 v = (s8)RAM_O8(ax) * 4 + dx;
	TX[0] = MUL(M[0], v); TX[1] = MUL(M[1], v); TX[2] = MUL(M[2], v);
	v = (s8)RAM_O8(ay) * 4 + dy;
	TY[0] = MUL(M[3], v); TY[1] = MUL(M[4], v); TY[2] = MUL(M[5], v);
	v = (s8)RAM_O8(az) * 4 + dz;
	TZ[0] = MUL(M[6], v); TZ[1] = MUL(M[7], v); TZ[2] = MUL(M[8], v);
	if (!point(pb[0], TX[0] + TY[0] + TZ[0], TX[1] + TY[1] + TZ[1], TX[2] - TY[2] + TZ[2], true)) {
		pb[0][2] = MARQUE;
		return true;
	}
	for (u32 k = 1; k < nx; k++) {
		v = (s8)RAM_O8(ax + k) * 4 + dx;
		TX[3 * k] = MUL(M[0], v); TX[3 * k + 1] = MUL(M[1], v); TX[3 * k + 2] = MUL(M[2], v);
	}
	for (u32 k = 1; k < ny; k++) {
		v = (s8)RAM_O8(ay + k) * 4 + dy;
		TY[3 * k] = MUL(M[3], v); TY[3 * k + 1] = MUL(M[4], v); TY[3 * k + 2] = MUL(M[5], v);
	}
	for (u32 k = 1; k < nz; k++) {
		v = (s8)RAM_O8(az + k) * 4 + dz;
		TZ[3 * k] = MUL(M[6], v); TZ[3 * k + 1] = MUL(M[7], v); TZ[3 * k + 2] = MUL(M[8], v);
	}
	u32 vl = RAM_L32A(ob + 0x10);
	s32 n = (s16)rd16s(vl);
	if (esclave) {
		vl += 2 + 6 * n;
		n = (s16)rd16s(vl);
		if (n - 1 == 0)
			return false;
	} else if (n - 1 <= 0)
		return false;
	if (n > 256)   // tampon du jeu : 256 points
		n = 256;
	const ram8 *s = saturn_bloc(vl + 8, 6 * (n - 1));
	if (!s)
		return true;
	const u32 mx = 3 * nx, my = 3 * ny, mz = 3 * nz;
	for (s32 i = 1; i < n; i++, s += 6) {
		const u32 ix = RAM_L16A(s) >> 2, iy = RAM_L16A(s + 2) >> 2, iz = RAM_L16A(s + 4) >> 2;
		if (ix >= mx || iy >= my || iz >= mz) {   // hors des tables (jamais vu) : sommet marqué
			pb[i][2] = MARQUE;
			continue;
		}
		if (!point(pb[i], TX[ix] + TY[iy] + TZ[iz], TX[ix + 1] + TY[iy + 1] + TZ[iz + 1], TX[ix + 2] - TY[iy + 2] + TZ[iz + 2], false))
			pb[i][2] = MARQUE;
	}
	return false;
}

// Projection directe. Vrai : objet rejeté.
LV_ITCM static bool proj_direct(const ram8 *ob, s16 (*pb)[3], bool esclave) {
	u32 vl = RAM_L32A(ob + 0x10);
	if (esclave)
		vl += 2 + 6 * (s16)rd16s(vl);
	s32 n = (s16)rd16s(vl);
	if (n <= 0) {   // maître : le jeu bouclerait (jamais vu)
		pb[0][2] = MARQUE;
		return true;
	}
	if (n > 256)
		n = 256;
	const ram8 *s = saturn_bloc(vl + 2, 6 * n);
	if (!s) {
		pb[0][2] = MARQUE;
		return true;
	}
	const s32 dx = (s16)RAM_L16A(ob) - oeil[0], dy = (s16)RAM_L16A(ob + 2) - oeil[1], dz = (s16)RAM_L16A(ob + 4) - oeil[2];
	for (s32 i = 0; i < n; i++, s += 6) {
		const s32 a = (s16)RAM_L16A(s) + dx, b = (s16)RAM_L16A(s + 2) + dy, c = (s16)RAM_L16A(s + 4) + dz;
		const s32 X = MUL(M[0], a) + MUL(M[3], b) + MUL(M[6], c);
		const s32 Y = MUL(M[1], a) + MUL(M[4], b) + MUL(M[7], c);
		const s32 Z = MUL(M[2], a) - MUL(M[5], b) + MUL(M[8], c);
		if (!point(pb[i], X, Y, Z, true)) {
			if (i == 0) {
				pb[0][2] = MARQUE;
				return true;
			}
			pb[i][2] = MARQUE;
		}
		if (i == 0 && esclave && n == 1) {
			pb[0][2] = MARQUE;
			return true;
		}
	}
	return false;
}

static inline u32 texture_courante(u32 tex) {
	if (tex >= (u32)anim_b0)
		for (int k = 0; k < 4; k++)
			if (tex == (u32)anim_b[k])
				return (u32)anim_c[k] & 0xFFFF;
	return tex;
}

// Faces d'un objet (maître 0x06019020, esclave 0x06018F80).
LV_ITCM static void faces(u32 o, const ram8 *ob, s16 (*pb)[3], bool esclave, u8 groupe) {
	if (pb[0][2] < 0)
		return;
	u32 f = RAM_L32A(ob + 0x1C);
	if (esclave) {
		f += 2 + (s16)rd16s(f);
		if (rd8(f) == 0xFF)
			return;
	} else
		f += 2;
	// liste des faces validée par blocs de 32 faces (saturn_bloc : pages prêtées vérifiées), face par face près d'une limite
	const ram8 *p = NULL;
	u32 reste = 0;
	for (;; f += 8, p += 8) {
		if (!reste) {
			p = saturn_bloc(f, 8 * 32);
			reste = 32;
			if (!p) {
				p = saturn_bloc(f, 8);
				reste = 1;
				if (!p)
					return;
			}
		}
		reste--;
		const u32 attr = RAM_L16A(p);
		const s16 *a = pb[RAM_O8(p + 2)], *d = pb[RAM_O8(p + 3)], *c = pb[RAM_O8(p + 4)], *b = pb[RAM_O8(p + 5)];
		if (a[2] <= 0 || d[2] <= 0 || c[2] <= 0)
			goto suite;
		if (!(attr & 0x2000)) {
			const s32 croix = (s32)(c[1] - d[1]) * (d[0] - a[0]) - (s32)(d[1] - a[1]) * (c[0] - d[0]);
			if ((s32)(croix ^ ((attr & 0x4000) ? 0x80000000u : 0)) >= 0)
				goto suite;
		}
		if (b[2] <= 0)
			goto suite;
		{
			const int h = (a[0] >= 176) + (b[0] >= 176) + (c[0] >= 176) + (d[0] >= 176);
			const int g = (a[0] <= -176) + (b[0] <= -176) + (c[0] <= -176) + (d[0] <= -176);
			const int bas = (a[1] >= 120) + (b[1] >= 120) + (c[1] >= 120) + (d[1] >= 120);
			const int haut = (a[1] <= -120) + (b[1] <= -120) + (c[1] <= -120) + (d[1] <= -120);
			if (h + g == 4 || bas == 4 || haut == 4)
				goto suite;
			const s32 z0 = a[2], z1 = b[2], z2 = c[2], z3 = d[2];
			u32 cle;
			switch ((attr >> 10) & 3) {
			case 0: cle = (u32)(z0 + z1 + z2 + z3) >> 2; break;
			case 1: cle = z0; if ((u32)z1 > cle) cle = z1; if ((u32)z2 > cle) cle = z2; if ((u32)z3 > cle) cle = z3; break;
			case 2: cle = z0; if ((u32)z1 < cle) cle = z1; if ((u32)z2 < cle) cle = z2; if ((u32)z3 < cle) cle = z3; break;
			default: cle = DESC_ZMAX; break;
			}
			if (cle >= 0xC00)
				goto suite;
			LvCmd *e;
			if (esclave) {
				if (ns >= LV_ESCLAVE_MAX)
					goto suite;
				e = &lv_cmd[LV_MAITRE_MAX + ns++];
			} else {
				if (nm >= LV_MAITRE_MAX)
					goto suite;
				e = &lv_cmd[nm++];
			}
			const u32 o6 = RAM_O8(p + 6);
			u32 pmod = 0x108C | ((h + g + bas + haut) ? 0 : 0x800);
			if (attr & 0x1000) pmod |= 3;
			if (attr & 0x0200) pmod |= 0x100;
			const ram8 *gt = gour + ((o6 & 0xC0) << 1);
			e->g[0] = (u16)RAM_L16A(gt + 2 * ((u32)(z0 + 8) >> 6));
			e->g[1] = (u16)RAM_L16A(gt + 2 * ((u32)(z1 + 8) >> 6));
			e->g[2] = (u16)RAM_L16A(gt + 2 * ((u32)(z2 + 8) >> 6));
			e->g[3] = (u16)RAM_L16A(gt + 2 * ((u32)(z3 + 8) >> 6));
			if ((e->g[0] | e->g[1] | e->g[2] | e->g[3]) == 0x4210)
				pmod &= ~4u;
			e->x[0] = a[0]; e->y[0] = a[1];
			e->x[1] = b[0]; e->y[1] = b[1];
			e->x[2] = c[0]; e->y[2] = c[1];
			e->x[3] = d[0]; e->y[3] = d[1];
			e->pmod = (u16)pmod;
			e->tex = (u16)texture_courante(attr & 0x1FF);
			e->cle = (u16)cle;
			e->genre = LV_FACE;
			e->groupe = groupe;
			e->objet = o;
		}
	suite:
		if (attr & 0x8000)
			return;
	}
}

// Zone des entités du décor (0x060E4F00, 32 octets chacune) jusqu'à la file des effets : un seul saturn_bloc pour la boucle.
#define DECOR_ZONE (FILE_FX - DECOR)
static inline const ram8 *entite(const ram8 *zone, u32 o) {
	return zone && o - DECOR < DECOR_ZONE ? zone + (o - DECOR) : saturn_bloc(o, 0x20);
}

// +8 (mot) : +9 bit 0 ou +0xA bit 7 : objet caché.
static inline bool affichable(u32 etat) { return !(etat & 0x00018000u); }

// Identifiant de polygone des faces demi-transparentes : décor 7, objets 8 à 62 (rendu.c).
static inline u8 groupe_objet(u32 o) { return (u8)(8 + ((o - OBJETS) >> 8) % 55); }

void lv_esclave(void) {
	if (!pret)
		return;
	for (u32 o = OBJETS;; o += 0x100) {
		const ram8 *ob = saturn_bloc(o, 0x20);
		if (!ob)
			return;
		const u32 etat = RAM_L32A(ob + 8);
		if ((s32)etat < 0)
			break;
		if ((etat & 0x00080000u) || !affichable(etat))
			continue;
		bool t = (etat & 0x00020000u) ? proj_direct(ob, pts, true) : proj_indexe(ob, pts, true);
		if (!t)
			faces(o, ob, pts, true, groupe_objet(o));
	}
	const ram8 *zone = saturn_bloc(DECOR, DECOR_ZONE);
	for (u32 o = DECOR;; o += 32) {
		const ram8 *ob = entite(zone, o);
		if (!ob)
			return;
		const u32 etat = RAM_L32A(ob + 8);
		if ((s32)etat < 0)
			break;
		if (!affichable(etat))
			continue;
		if (!proj_indexe(ob, pts, true))
			faces(o, ob, pts, true, 7);
	}
}

// Entités du décor (fin de 0x06018E1C, maître) : comme lv_objet(e, true) pour chacune, dans l'ordre. Rend la 1re entité de fin
// (+8 négatif ; 0 si la RAM manque), laissée dans r9 par le jeu.
u32 lv_decor(void) {
	const ram8 *zone = saturn_bloc(DECOR, DECOR_ZONE);
	for (u32 o = DECOR;; o += 32) {
		ram8 *ob = (ram8 *)entite(zone, o);
		if (!ob)
			return 0;
		const u32 etat = RAM_L32A(ob + 8);
		if ((s32)etat < 0)
			return o;
		if (!affichable(etat))
			continue;
		RAM_O8(ob + 0xB) &= 0xEF;   // bit 0x10 (« à l'écran ») effacé, jamais reposé pour le décor
		if (!pret)
			continue;
		if (!proj_indexe(ob, pts, false))
			faces(o, ob, pts, false, 7);
	}
}

bool lv_objet(u32 o, bool decor) {
	const ram8 *ob = saturn_bloc(o, 0x20);
	if (!ob || !pret)
		return true;
	wr8(o + 0xB, rd8(o + 0xB) & 0xEF);
	const u32 etat = RAM_L32A(ob + 8);
	bool t = (!decor && (etat & 0x00020000u)) ? proj_direct(ob, pts, false) : proj_indexe(ob, pts, false);
	if (t)
		return true;
	if (!decor)
		wr8(o + 0xB, rd8(o + 0xB) | 0x10);
	faces(o, ob, pts, false, decor ? 7 : groupe_objet(o));
	return false;
}

void lv_curseurs_ecrire(void) {
	wr32(CURSEUR_A, cmd_base + 32 * (u32)nm);
	wr32(CURSEUR_B, CLES_MAITRE + 2 * (u32)nm);
}

void lv_sprite(u32 o, u32 cmd, u32 cle) {
	if (nm >= LV_MAITRE_MAX)
		return;
	const ram8 *c = saturn_bloc(cmd, 32);
	if (!c)
		return;
	LvCmd *e = &lv_cmd[nm++];
	e->x[0] = (s16)RAM_L16A(c + 0xC); e->y[0] = (s16)RAM_L16A(c + 0xE);
	e->x[2] = (s16)RAM_L16A(c + 0x14); e->y[2] = (s16)RAM_L16A(c + 0x16);
	e->pmod = (u16)RAM_L16A(c + 4);
	const u32 grd = 0x060FA500u + 8 * ((cmd - 0x060E9700u) >> 5);   // 0x060192D0 : Gouraud de la commande
	for (int k = 0; k < 4; k++)
		e->g[k] = (u16)rd16s(grd + 2 * k);
	e->tex = 0;
	e->cle = (u16)cle;
	e->genre = LV_SPRITE;
	e->groupe = groupe_objet(o);
	e->objet = o;
}

void lv_effets(void) {
	// commandes écrites entre la fin de 0x06018E1C et ici (0x060115F8, *0x06024048...) : comptées, pas dessinées (jamais vues)
	const u32 cur = rd32(CURSEUR_A);
	if (cur > cmd_base + 32 * (u32)nm && cur <= cmd_base + 32 * LV_MAITRE_MAX)
		while (nm < (int)((cur - cmd_base) >> 5))
			lv_cmd[nm++].cle = 0xFFFF;   // jamais placées par lv_trier
	u32 q = FILE_FX;
	for (; (s16)rd16s(q + 0xC) >= 0; q += 32) {
		if (nm >= LV_MAITRE_MAX)
			break;
		LvCmd *e = &lv_cmd[nm++];
		e->cle = (u16)rd16s(q + 0xE);
		e->genre = LV_FX;
		e->objet = 0;
		if (nfx < LV_FX_MAX) {
#if defined(ARM9)
			sprites_fx_lire(q, &lv_fx[nfx]);   // image de l'effet rangée dans sa zone (sprites.c)
#endif
			e->tex = (u16)nfx++;
		} else
			e->cle = 0xFFFF;   // jamais placée (file de 64 au plus)
	}
	lv_curseurs_ecrire();
	wr16(FILE_FX + 0xC, 0xFFFF);
}

// Tri par base (clés < 0xC00 : deux passes de 6 bits, stable), clés décroissantes : maître dans l'ordre d'écriture puis esclave.
LV_ITCM void lv_trier(void) {
	static u16 a[LV_MAX], b[LV_MAX];
	static u16 cle[LV_MAX];
	int n = 0;
	for (int i = 0; i < nm; i++)
		if (lv_cmd[i].cle < 0xC00) {
			cle[n] = (u16)(0xBFF - lv_cmd[i].cle);
			a[n++] = (u16)i;
		}
	for (int i = 0; i < ns; i++)
		if (lv_cmd[LV_MAITRE_MAX + i].cle < 0xC00) {
			cle[n] = (u16)(0xBFF - lv_cmd[LV_MAITRE_MAX + i].cle);
			a[n++] = (u16)(LV_MAITRE_MAX + i);
		}
	// passe 1 : 6 bits bas, de a (avec cle[] rangé comme a) vers b ; passe 2 : 6 bits hauts, de b vers lv_ordre
	static u16 kb[LV_MAX];
	u16 c[64];
	memset(c, 0, sizeof c);
	for (int i = 0; i < n; i++)
		c[cle[i] & 63]++;
	for (u32 k = 0, t = 0; k < 64; k++) { const u32 x = c[k]; c[k] = (u16)t; t += x; }
	for (int i = 0; i < n; i++) {
		const u32 j = c[cle[i] & 63]++;
		b[j] = a[i];
		kb[j] = cle[i];
	}
	memset(c, 0, sizeof c);
	for (int i = 0; i < n; i++)
		c[kb[i] >> 6]++;
	for (u32 k = 0, t = 0; k < 64; k++) { const u32 x = c[k]; c[k] = (u16)t; t += x; }
	for (int i = 0; i < n; i++)
		lv_ordre[c[kb[i] >> 6]++] = b[i];
	lv_nb = n;
	lv_image++;
}

void lv_decor_seul(void) {
	lv_debut();
	for (u32 o = DECOR;; o += 32) {
		const ram8 *ob = saturn_bloc(o, 0x20);
		if (!ob)
			break;
		const u32 etat = RAM_L32A(ob + 8);
		if ((s32)etat < 0)
			break;
		if (!affichable(etat))
			continue;
		if (!proj_indexe(ob, pts, true))
			faces(o, ob, pts, true, 7);
		lv_objet(o, true);
	}
	lv_trier();
}

bool lv_objet_a_lecran(u32 o) {
	const ram8 *ob = saturn_bloc(o, 0x20);
	if (!ob)
		return false;
	s32 m[9], e[3];
	memcpy(m, M, sizeof m);
	memcpy(e, oeil, sizeof e);
	const ram8 *r = recip;
	for (int k = 0; k < 9; k++)
		M[k] = (s32)rd32(CAM_MATRICE + 4 * k);
	for (int k = 0; k < 3; k++)
		oeil[k] = (s16)rd16s(CAM_OEIL + 2 * k);
	recip = saturn_bloc(A(0x06014514u), 4 * 0xC00);
	static s16 pb[256][3];
	if (!recip) {
		recip = r;
		memcpy(M, m, sizeof m);
		memcpy(oeil, e, sizeof e);
		return false;
	}
	const u32 etat = RAM_L32A(ob + 8);
	const bool t = (etat & 0x00020000u) ? proj_direct(ob, pb, false) : proj_indexe(ob, pb, false);
	memcpy(M, m, sizeof m);
	memcpy(oeil, e, sizeof e);
	recip = r;
	return !t;
}
