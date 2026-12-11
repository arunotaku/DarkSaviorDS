// G2 : classement des faces du décor pour une boîte d'yeux (include/cellules.h).
//
// Règle du jeu (rendu.c point_garde, fenêtre FEN_SOMMET -1024 / 1023 / -1024 / 1023) pour un point P et un oeil E, d = P - E,
// sommes sur 32 bits : Zl = prof . d, Xl = vm0 . d, Yl = vm1 . d ; Zi = Zl >> 16 (arrondi vers le bas, sans débordement),
// K = Zi << 16 ; gardé <=> 1 <= Zi <= 0xBFF, -1023 K <= f Xl < 1023 K, -1022 K <= f Yl < 1024 K.
// Comme Zl - 65536 < K <= Zl :
//  - gardé si 65536 <= Zl < 0xC00 x 65536, f Xl + 1023 Zl >= 1023 x 65536, 1023 Zl - f Xl >= 1023 x 65536,
//    1024 Zl - f Yl >= 1024 x 65536, f Yl + 1022 Zl >= 1022 x 65536 ;
//  - refusé si Zl < 65536, ou Zl >= 0xC00 x 65536, ou f Xl + 1023 Zl < 0, ou 1023 Zl - f Xl <= 0, ou 1024 Zl - f Yl <= 0,
//    ou f Yl + 1022 Zl < 0.
// Toutes linéaires en d : leur minimum et leur maximum sur la boîte des yeux sont exacts (bornes de c . E prises coin par coin),
// et sans débordement des sommes 32 bits du jeu (Zl, Xl, Yl dans les 32 bits signés sur toute la boîte), sinon rien n'est conclu.
//
// Écran DS (rendu.c projection_pas : pyramide de l'écran Saturn 352 x 240, n x 176 / f tronqué, donc plus étroite) : un sommet V
// (<< e) est hors du bord droit si f Xn - 178 Zn > marge, Xn = vm0 . (V - (E << e)) (16.16), Zn > 0 ; 178 au lieu de 176 et la
// marge (f + 180) (16 S + 8 x 65536), S = somme des |V - (E << e)|, couvrent la matrice de la DS (m >> 4 : 16 par terme) et ses
// arrondis. Une face opaque dont les 4 sommets sont hors d'un même bord pour tout oeil ne donne aucun point (polygone convexe,
// découpé par le moteur 3D) : sautée. Jamais pour une face « fond » (dessinée par dessiner_fond) ni transparente (décalée vers la
// caméra), ni si un sommet sort des 16 bits (glVertex3v16 le replierait).
#include "cellules.h"

#define F_Z 0
#define F_X 1
#define F_Y 2
#define F_1 3   // f Xl + 1023 Zl
#define F_2 4   // 1023 Zl - f Xl
#define F_3 5   // 1024 Zl - f Yl
#define F_4 6   // f Yl + 1022 Zl
#define S_0 7   // bords de l'écran : f Xn - 178 Zn, -f Xn - 178 Zn, f Yn - 122 Zn, -f Yn - 122 Zn

#define UN ((s64)65536)
#define S32_MIN (-(s64)0x80000000)
#define S32_MAX ((s64)0x7FFFFFFF)
#define QUAD_MODE_TRI(q) (((q)->drapeaux >> 2) & 3)

void cel_preparer(CelVue *v, const s32 prof[3], const s32 vm0[3], const s32 vm1[3], s32 f, int e, const s32 lo[3], const s32 hi[3]) {
	v->f = f;
	v->e = e;
	for (int j = 0; j < 3; j++) {
		v->prof[j] = prof[j];
		v->vm0[j] = vm0[j];
		v->vm1[j] = vm1[j];
		v->lo[j] = lo[j];
		v->hi[j] = hi[j];
		const s64 z = prof[j], x = vm0[j], y = vm1[j];
		v->c[F_Z][j] = z;
		v->c[F_X][j] = x;
		v->c[F_Y][j] = y;
		v->c[F_1][j] = f * x + 1023 * z;
		v->c[F_2][j] = 1023 * z - f * x;
		v->c[F_3][j] = 1024 * z - f * y;
		v->c[F_4][j] = f * y + 1022 * z;
		v->c[S_0 + 0][j] = f * x - 178 * z;
		v->c[S_0 + 1][j] = -f * x - 178 * z;
		v->c[S_0 + 2][j] = f * y - 122 * z;
		v->c[S_0 + 3][j] = -f * y - 122 * z;
	}
	for (int k = 0; k < CEL_FORMES; k++) {
		s64 mn = 0, mx = 0;
		for (int j = 0; j < 3; j++) {
			const s64 a = v->c[k][j] * lo[j], b = v->c[k][j] * hi[j];
			mn += a < b ? a : b;
			mx += a < b ? b : a;
		}
		if (k >= S_0) {   // bords de l'écran : oeil << e
			mn *= (s64)1 << e;
			mx *= (s64)1 << e;
		}
		v->emin[k] = mn;
		v->emax[k] = mx;
	}
	for (int j = 0; j < 3; j++) {
		v->los[j] = (s64)lo[j] << e;
		v->his[j] = (s64)hi[j] << e;
	}
	v->emax_zs = v->emax[F_Z] * ((s64)1 << e);
}

// Bornes sur la boîte des yeux d'une forme k de la règle (0-6) pour des points P dans [plo, phi] (un seul point : plo = phi).
static inline void bornes(const CelVue *v, int k, const s32 plo[3], const s32 phi[3], s64 *mn, s64 *mx) {
	s64 a = 0, b = 0;
	for (int j = 0; j < 3; j++) {
		const s64 c = v->c[k][j];
		a += c >= 0 ? c * plo[j] : c * phi[j];
		b += c >= 0 ? c * phi[j] : c * plo[j];
	}
	*mn = a - v->emax[k];
	*mx = b - v->emin[k];
}

#define GARDE 1
#define REJET 2
// Règle du jeu pour tous les P de [plo, phi] et tous les yeux : GARDE (toujours gardés), REJET (toujours refusés, par une même
// condition), 0 sinon.
static int regle(const CelVue *v, const s32 plo[3], const s32 phi[3]) {
	s64 mn[7], mx[7];
	for (int k = 0; k < 7; k++)
		bornes(v, k, plo, phi, &mn[k], &mx[k]);
	for (int k = 0; k < 3; k++)
		if (mn[k] < S32_MIN || mx[k] > S32_MAX)
			return 0;   // sommes du jeu repliées : rien de sûr
	if (mx[F_Z] < UN || mn[F_Z] >= 0xC00 * UN || mx[F_1] < 0 || mx[F_2] <= 0 || mx[F_3] <= 0 || mx[F_4] < 0)
		return REJET;
	if (mn[F_Z] >= UN && mx[F_Z] <= 0xC00 * UN - 1 && mn[F_1] >= 1023 * UN && mn[F_2] >= 1023 * UN && mn[F_3] >= 1024 * UN
	    && mn[F_4] >= 1022 * UN)
		return GARDE;
	return 0;
}

// prof . P, vm0 . P, vm1 . P (exacts, 64 bits).
static inline void produits(const CelVue *v, const s32 P[3], s64 *z, s64 *x, s64 *y) {
	*z = (s64)v->prof[0] * P[0] + (s64)v->prof[1] * P[1] + (s64)v->prof[2] * P[2];
	*x = (s64)v->vm0[0] * P[0] + (s64)v->vm0[1] * P[1] + (s64)v->vm0[2] * P[2];
	*y = (s64)v->vm1[0] * P[0] + (s64)v->vm1[1] * P[1] + (s64)v->vm1[2] * P[2];
}

// regle pour un seul point, de ses produits (mêmes formes : 2 produits de plus par la focale).
static inline int regle_point(const CelVue *v, s64 z, s64 x, s64 y) {
	const s64 fx = v->f * x, fy = v->f * y, z1023 = z * 1023;
	const s64 val[7] = {z, x, y, fx + z1023, z1023 - fx, z * 1024 - fy, fy + z * 1022};
	s64 mn[7], mx[7];
	for (int k = 0; k < 7; k++) {
		mn[k] = val[k] - v->emax[k];
		mx[k] = val[k] - v->emin[k];
	}
	for (int k = 0; k < 3; k++)
		if (mn[k] < S32_MIN || mx[k] > S32_MAX)
			return 0;
	if (mx[F_Z] < UN || mn[F_Z] >= 0xC00 * UN || mx[F_1] < 0 || mx[F_2] <= 0 || mx[F_3] <= 0 || mx[F_4] < 0)
		return REJET;
	if (mn[F_Z] >= UN && mx[F_Z] <= 0xC00 * UN - 1 && mn[F_1] >= 1023 * UN && mn[F_2] >= 1023 * UN && mn[F_3] >= 1024 * UN
	    && mn[F_4] >= 1022 * UN)
		return GARDE;
	return 0;
}

// hors_ecran pour un seul sommet V (<< e), de ses produits.
static inline int hors_point(const CelVue *v, const s32 V[3], s64 z, s64 x, s64 y) {
	if (z - v->emax_zs <= 0)
		return 0;
	s64 somme = 0;
	for (int j = 0; j < 3; j++) {
		s64 a = V[j] - v->his[j], b = V[j] - v->los[j];
		a = a < 0 ? -a : a;
		b = b < 0 ? -b : b;
		somme += a > b ? a : b;
	}
	const s64 marge = ((s64)v->f + 180) * (16 * somme + 8 * UN), fx = v->f * x, fy = v->f * y, z178 = z * 178, z122 = z * 122;
	return (fx - z178 - v->emax[S_0 + 0] > marge) | (-fx - z178 - v->emax[S_0 + 1] > marge) << 1
	       | (fy - z122 - v->emax[S_0 + 2] > marge) << 2 | (-fy - z122 - v->emax[S_0 + 3] > marge) << 3;
}

// Bords de l'écran DS dont tous les V de [vlo, vhi] (<< e) sont dehors pour tous les yeux : bits 0-3.
static int hors_ecran(const CelVue *v, const s32 vlo[3], const s32 vhi[3]) {
	const int e = v->e;
	s64 zmin = 0, somme = 0;
	for (int j = 0; j < 3; j++) {
		const s64 c = v->c[F_Z][j];
		zmin += c >= 0 ? c * vlo[j] : c * vhi[j];
		const s64 l = (s64)v->lo[j] << e, h = (s64)v->hi[j] << e;
		s64 a = vlo[j] - h, b = vhi[j] - l;   // V - (E << e) dans [a, b]
		a = a < 0 ? -a : a;
		b = b < 0 ? -b : b;
		somme += a > b ? a : b;
	}
	if (zmin - v->emax_zs <= 0)
		return 0;   // un point peut être derrière l'oeil : pas de conclusion
	const s64 marge = ((s64)v->f + 180) * (16 * somme + 8 * UN);
	int h = 0;
	for (int p = 0; p < 4; p++) {
		s64 a = 0;
		for (int j = 0; j < 3; j++) {
			const s64 c = v->c[S_0 + p][j];
			a += c >= 0 ? c * vlo[j] : c * vhi[j];
		}
		if (a - v->emax[S_0 + p] > marge)
			h |= 1 << p;
	}
	return h;
}

// Un sommet de [vlo, vhi] peut-il être hors d'un bord pour un oeil (forme du bord > 0 quelque part) ? Sinon aucun test
// hors_point ne peut réussir (il demande la forme > marge > 0).
static bool ecran_possible(const CelVue *v, const s32 vlo[3], const s32 vhi[3]) {
	for (int p = 0; p < 4; p++) {
		s64 b = 0;
		for (int j = 0; j < 3; j++) {
			const s64 c = v->c[S_0 + p][j];
			b += c >= 0 ? c * vhi[j] : c * vlo[j];
		}
		if (b - v->emin[S_0 + p] > 0)
			return true;
	}
	return false;
}

int cel_classer_bloc(const CelVue *v, const Salle *s, int b, int n, const SalleBoite *boite, const s32 marge[3], CelMasque *m,
                     bool *bg_possible) {
	const int e = v->e, debut = b * SALLE_BLOC;
	u32 visiter = 0, sans_test = 0, rejetees = 0;
	int bloc_hors = 0, lues = 0, bloc_regle = 0;
	bool bloc_ecran = true;   // un sommet du bloc peut sortir de l'écran
	*bg_possible = false;
	if (boite && boite->l >= 0) {
		// tout le bloc (boîte de salle.c, rangs compris : élargie de la marge des rangs)
		const s32 vlo[3] = {boite->x - marge[0], boite->y - marge[1], boite->z - marge[2]};
		const s32 vhi[3] = {boite->x + boite->l + marge[0], boite->y + boite->h + marge[1], boite->z + boite->p + marge[2]};
		const s32 plo[3] = {vlo[0] >> e, vlo[1] >> e, vlo[2] >> e}, phi[3] = {vhi[0] >> e, vhi[1] >> e, vhi[2] >> e};
		bloc_regle = regle(v, plo, phi);
		if (bloc_regle == REJET) {   // toutes refusées, coins de bloc_garde compris
			m->visiter = m->sans_test = 0;
			return 1;
		}
		bloc_hors = hors_ecran(v, vlo, vhi) != 0;
		bloc_ecran = ecran_possible(v, vlo, vhi);
		if (bloc_regle == GARDE && !bloc_ecran) {   // toutes gardées, aucune hors de l'écran : envoyées sans test, sans les lire
			m->visiter = m->sans_test = n >= 32 ? 0xFFFFFFFFu : (1u << n) - 1;
			return 1;
		}
	}
	for (int i = 0; i < n; i++) {
		const u32 en = s->decor[debut + i];
		const DsvQuad *q = &s->quads[DSV_DECOR_QUAD(en)];
		if (q->texture >= s->nb_ids)
			continue;   // jamais dessinée (dessiner_quads)
		const s16 *p = s->poses[DSV_DECOR_POSE(en)];
		s32 V[4][3];
		bool v16 = true;
		for (int k = 0; k < 4; k++)
			for (int j = 0; j < 3; j++) {
				V[k][j] = q->s[k][j] + p[j];
				v16 &= V[k][j] == (s16)V[k][j];
			}
		const bool ecran = bloc_ecran && v16 && !(q->drapeaux & QUAD_TRANSP) && QUAD_MODE_TRI(q) != 3;
		if (ecran && bloc_hors)
			continue;   // bloc entier hors de l'écran
		lues++;
		int garde = 1, rejet = 0, hors = 0xF;
		for (int k = 0; k < 4; k++) {
			s64 z, x, y;   // produits de V ; ceux de P = V >> e, les mêmes si e = 0
			produits(v, V[k], &z, &x, &y);
			if (ecran && hors)
				hors &= hors_point(v, V[k], z, x, y);
			if (bloc_regle != GARDE) {   // bloc entier gardé : ses sommets aussi
				if (e) {
					const s32 P[3] = {V[k][0] >> e, V[k][1] >> e, V[k][2] >> e};
					produits(v, P, &z, &x, &y);
				}
				const int r = regle_point(v, z, x, y);
				garde &= r == GARDE;
				rejet |= r == REJET;
			}
		}
		if (ecran && hors)
			continue;   // hors d'un même bord de l'écran pour tout oeil
		if (rejet) {
			rejetees |= 1u << i;   // refusée par le jeu pour tout oeil (sautée si le bloc ne peut pas être « entier »)
			continue;
		}
		visiter |= 1u << i;
		if (garde)
			sans_test |= 1u << i;
	}
	if ((rejetees || (visiter & ~sans_test)) && boite && boite->l >= 0) {
		// bloc_garde (rendu.c) : 8 coins de la boîte gardés ; « entier », le bloc envoie toutes ses faces sans test. Un coin
		// toujours refusé : jamais « entier » pour cette boîte d'yeux. Sinon rendu.c refait bloc_garde pour ses faces à tester.
		bool possible = true;
		for (int k = 0; k < 8 && possible; k++) {
			const s32 P[3] = {(boite->x + (k & 1 ? boite->l : 0)) >> e, (boite->y + (k & 2 ? boite->h : 0)) >> e,
			                  (boite->z + (k & 4 ? boite->p : 0)) >> e};
			s64 z, x, y;
			produits(v, P, &z, &x, &y);
			possible = regle_point(v, z, x, y) != REJET;
		}
		if (possible) {   // « entier » possible : ces faces y sont envoyées sans test, comme aujourd'hui
			visiter |= rejetees;
			*bg_possible = true;
		}
	}
	m->visiter = visiter;
	m->sans_test = sans_test;
	return lues;
}
