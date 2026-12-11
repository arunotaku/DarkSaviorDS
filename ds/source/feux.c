// Feux d'artifice du fond PROGRAM.445 (011_06, 056_07) : déplacement, projection et carrés des bouquets, code DS (feux.h).
// Écrit depuis ce que font les routines 0x2617A4, 0x261190 et 0x26183C du module (docs/modules_a_la_demande.md « Feux
// d'artifice ») : mêmes octets écrits dans la zone du module, que relisent le jeu (positions, gravité, suite du tampon) et le
// rendu (points projetés, commandes) ; r8-r15 inchangés. Code ARM dans l'ITCM, tableaux lus et écrits par pointeur (zone du
// module, jamais prêtée) ; sans pointeur, mêmes calculs par rd* / wr*. Vérifié hors DS contre l'interpréteur SH-2 :
// outils/diagnostic/verifier_feux.py (outil local).
#ifndef FEUX_ESSAI
#include <nds.h>
#include "saturn_rt.h"
#define FEUX_ITCM __attribute__((section(".itcm.feux"), noinline))
#define FEUX_X3 1   // carrés dessinés depuis les points (FEUX_BLOC) : commandes non écrites
#else
#define FEUX_ITCM __attribute__((noinline))   // outil du PC : R, rd* / wr*, saturn_bloc, RAM_* fournis par l'essai
#define FEUX_X3 feux_essai_x3
#endif
#include "feux.h"

#define EN_LIGNE static inline __attribute__((always_inline))

// Données du module (zone 0x260000)
#define BOUQUET 0x002658C0u       // adresse des tableaux du bouquet courant
#define TAMPON_DEBUT 0x002658D0u  // début du tampon de commandes VDP1 des feux
#define TAMPON_SUITE 0x002658D4u  // place de la prochaine commande
#define CAMERA 0x00264890u        // adresse de la matrice de la caméra du module (9 mots, 16.16)
#define DECALAGE 0x00264898u      // translation ajoutée aux positions (3 mots)
// Tableaux d'un bouquet, depuis son adresse
#define GRAVITE 0x4u              // mot : grandit de PESANTEUR à chaque déplacement
#define POSITIONS 0x14u           // x, y, z (mots) par étincelle
#define VITESSES 0xC14u           // vx, vy, vz (mots)
#define POINTS 0x1814u            // x, y écran (demi-mots) par étincelle, pas de 6 octets
#define ETINCELLES 256u
#define PESANTEUR 0x28Fu
#define ECHELLE 0x3B6u            // x et y écran = (coordonnée / profondeur) x ECHELLE, en 16.16
#define TAMPON_MAX 0x6FFFu        // la suite n'avance plus au-delà (tampon plein : le bloc suivant réécrit celui-ci)

// Zone de la RAM Saturn lue ou écrite : pointeur direct (d) ou, à défaut, adresse par rd* / wr*.
typedef struct {
	ram8 *p;
	uint32_t a;
} Zone;
EN_LIGNE uint32_t lire32(bool d, Zone z, uint32_t o) { return d ? RAM_L32A(z.p + o) : rd32(z.a + o); }
EN_LIGNE int32_t lire16(bool d, Zone z, uint32_t o) { return d ? (int16_t)RAM_L16A(z.p + o) : (int32_t)rd16s(z.a + o); }
EN_LIGNE void ecrire32(bool d, Zone z, uint32_t o, uint32_t v) {
	if (d)
		RAM_E32A(z.p + o, v);
	else
		wr32(z.a + o, v);
}
EN_LIGNE void ecrire16(bool d, Zone z, uint32_t o, uint32_t v) {
	if (d)
		RAM_E16A(z.p + o, v);
	else
		wr16(z.a + o, v);
}
// n octets en a, lus et écrits par mots (alignement m + 1) : pointeur direct, ou p = NULL
static Zone zone(uint32_t a, uint32_t n, uint32_t m) {
	Zone z = {NULL, a};
	if (!(a & m))
		z.p = saturn_bloc(a, n);
	return z;
}

// Quotient de n / d tronqué, borné aux 32 bits signés ; d = 0 : borne du signe de n (comme le diviseur du SH-2 émulé,
// saturn_rt.c). Diviseur matériel de la DS.
EN_LIGNE int32_t quotient(int64_t n, int32_t d) {
	if (!d)
		return n < 0 ? INT32_MIN : INT32_MAX;
#ifdef FEUX_ESSAI
	int64_t q = n / d;
#else
	REG_DIVCNT = DIV_64_32;
	REG_DIV_NUMER = n;
	REG_DIV_DENOM_L = d;
	while (REG_DIVCNT & DIV_BUSY)
		;
	int64_t q = REG_DIV_RESULT;
#endif
	return q > INT32_MAX ? INT32_MAX : q < INT32_MIN ? INT32_MIN : (int32_t)q;
}

// --- Déplacement : chaque étincelle avance de pas fois sa vitesse, la pesanteur g retirée de vy à chaque pas ---
EN_LIGNE void avancer(bool d, Zone pos, Zone vit, uint32_t pas, uint32_t g) {
	for (uint32_t o = 0; o < 12 * ETINCELLES; o += 12) {
		ecrire32(d, pos, o, lire32(d, pos, o) + pas * lire32(d, vit, o));
		ecrire32(d, pos, o + 4, lire32(d, pos, o + 4) + pas * (lire32(d, vit, o + 4) - g));
		ecrire32(d, pos, o + 8, lire32(d, pos, o + 8) + pas * lire32(d, vit, o + 8));
	}
}

// --- Projection : n points de 12 octets (src) -> x, y écran (dst, 6 octets par point) ---
typedef struct {
	int32_t ligne[3][3];   // ligne i : mots i, i + 3, i + 6 de la matrice de la caméra
	uint32_t decalage[3];
} Camera;

EN_LIGNE void projeter_points(bool d, const Camera *c, Zone src, Zone dst, uint32_t n) {
	for (uint32_t k = 0; k < n; k++) {
		uint32_t v[3], r[3];
		for (int j = 0; j < 3; j++)
			v[j] = lire32(d, src, 12 * k + 4 * j) + c->decalage[j];
		for (int i = 0; i < 3; i++) {
			uint64_t s = 0;   // somme sur 64 bits (débordement compris), bits 16-47 gardés
			for (int j = 0; j < 3; j++)
				s += (uint64_t)((int64_t)c->ligne[i][j] * (int32_t)v[j]);
			r[i] = (uint32_t)(s >> 16);
		}
		const uint32_t x = (uint32_t)quotient((int64_t)(int32_t)r[0] * 65536, (int32_t)r[2]) * ECHELLE;
		const uint32_t y = (uint32_t)quotient((int64_t)(int32_t)r[1] * 65536, (int32_t)r[2]) * ECHELLE;
		ecrire16(d, dst, 6 * k, x >> 16);
		ecrire16(d, dst, 6 * k + 2, 0u - (uint32_t)(int16_t)(y >> 16));
	}
}

static void camera_lire(Camera *c) {
	const uint32_t m = rd32(CAMERA);
	for (int i = 0; i < 3; i++) {
		for (int j = 0; j < 3; j++)
			c->ligne[i][j] = (int32_t)rd32(m + 4 * (i + 3 * j));
		c->decalage[i] = rd32(DECALAGE + 4 * i);
	}
}

FEUX_ITCM static void projeter(uint32_t dst, uint32_t src, uint32_t n) {
	if ((int32_t)n <= 0)
		return;
	Camera c;
	camera_lire(&c);
	const Zone s = zone(src, 12 * n, 3), p = zone(dst, 6 * n, 1);
	if (s.p && p.p)
		projeter_points(true, &c, s, p, n);
	else
		projeter_points(false, &c, s, p, n);
}

FEUX_ITCM void feux_projeter(void) {
	projeter(R[4], R[5], R[6]);
}

FEUX_ITCM void feux_deplacer(void) {
	const uint32_t pas = R[4], b = rd32(BOUQUET), g = rd32(b + GRAVITE) + PESANTEUR;
	wr32(b + GRAVITE, g);
	const Zone pos = zone(b + POSITIONS, 12 * ETINCELLES, 3), vit = zone(b + VITESSES, 12 * ETINCELLES, 3);
	if (pos.p && vit.p)
		avancer(true, pos, vit, pas, g);
	else
		avancer(false, pos, vit, pas, g);
	projeter(b + POINTS, b + POSITIONS, ETINCELLES);
}

// --- Carrés : une commande VDP1 de 32 octets par étincelle (+0 = 4 : polygone, +6 couleur, +0xC à +0x1A : coins x - 1 / x + 1,
// y - 1 / y + 1 autour du point), à la suite du tampon ; les autres champs ne changent pas ---
EN_LIGNE void carres(bool d, Zone cmd, Zone pts, uint32_t couleur) {
	for (uint32_t k = 0; k < ETINCELLES; k++) {
		const uint32_t o = 32 * k;
		const uint32_t x = (uint32_t)lire16(d, pts, 6 * k), y = (uint32_t)lire16(d, pts, 6 * k + 2);
		ecrire16(d, cmd, o, 4);
		ecrire16(d, cmd, o + 6, couleur);
		ecrire16(d, cmd, o + 0xC, x - 1);
		ecrire16(d, cmd, o + 0xE, y - 1);
		ecrire16(d, cmd, o + 0x10, x + 1);
		ecrire16(d, cmd, o + 0x12, y - 1);
		ecrire16(d, cmd, o + 0x14, x + 1);
		ecrire16(d, cmd, o + 0x16, y + 1);
		ecrire16(d, cmd, o + 0x18, x - 1);
		ecrire16(d, cmd, o + 0x1A, y + 1);
	}
}

FEUX_ITCM void feux_polygones(void) {
	const uint32_t couleur = R[4] & 0xFFFFu, a = rd32(TAMPON_SUITE), points = rd32(BOUQUET) + POINTS;
	const Zone cmd = zone(a, 32 * ETINCELLES, 3), pts = zone(points, 6 * ETINCELLES, 1);
	if (FEUX_X3 && cmd.p) {   // bloc marqué : le rendu dessine les carrés depuis les points
		ecrire16(true, cmd, 0, 4);
		ecrire16(true, cmd, 2, FEUX_BLOC);
		ecrire16(true, cmd, 6, couleur);
		ecrire32(true, cmd, 0xC, points);
	} else {
		if ((uint32_t)lire16(cmd.p != NULL, cmd, 2) == (uint32_t)(int16_t)FEUX_BLOC)   // marque d'un bloc précédent
			ecrire16(cmd.p != NULL, cmd, 2, 0);
		if (cmd.p && pts.p)
			carres(true, cmd, pts, couleur);
		else
			carres(false, cmd, pts, couleur);
	}
	const uint32_t fin = a + 32 * ETINCELLES;
	if ((int32_t)(fin - rd32(TAMPON_DEBUT)) <= (int32_t)TAMPON_MAX)
		wr32(TAMPON_SUITE, fin);
}
