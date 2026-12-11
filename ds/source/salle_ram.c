// Salle construite depuis la carte en RAM Saturn, sans fichier .dsv (docs/chargeur_de_salle.md).
//
// Le jeu lit une carte (PROGRAM.008-107) une seule fois : données en 0x06060000, descripteurs de textures en 0x0607F800,
// pixels envoyés au VDP1 (0x06017DB0). À chaque entrée de salle, 0x0601786C recopie les objets du décor de la salle (table A)
// en entités 0x060E4F00 (0x06017894), que l'afficheur 0x06018E1C parcourt à chaque image : 0x06019020 lit les faces de chaque
// entité (+0x1C) et les envoie au VDP1. La DS lit la même table, de la même façon (maillages_objet), une fois par salle : la
// salle courante, et aussi ses voisines sans fondu (portes « mode 4 », salle.c) avant que le jeu y entre. Comme la Saturn, elle
// garde chaque type posé une fois (ses faces en quads de son moteur 3D) et pose ses objets (entrées et poses du décor, salle.h) ;
// en virgule fixe : faces superposées avancées vers la caméra (rang gardé par
// face posée : 9 sur 10 le sont par la face d'un autre objet, mesure faite sur les 812 salles), quads
// élargis, x et z échangés. Les modèles des acteurs (porte, caisse) viennent de la table des
// types de la carte, les acteurs de la table de la salle. Le résultat a la forme d'un fichier DSV2 sans pixels (salle.h) ;
// salle.c lit ensuite les pixels des seules textures absentes de la VRAM.
//
// Objet du décor (table A, 8 octets) : x/4, y/4, z/4, type. Type (16 octets, table C) : +0 sommets, +4 faces, +8/+10
// coordonnées (mots depuis C, octets depuis C sur 32 bits), comme 0x06017894 les lit.
#include <stdlib.h>
#include <string.h>
#include "salle_ram.h"
#include "systemes.h"
#include "salle_fichier.h"

#define DESCRIPTEURS 0x0607F800u   // 512 descripteurs de textures de la carte (fichier 0x0-0x800), [a][c]
#define TABLE_A      0x060FE1DCu   // adresse de la table des salles (0x06017894)
#define TABLE_C      0x060FE1E0u   // adresse de la table des types
#define TABLE_B      0x060FE1E4u   // adresse des palettes
#define SCENES       0x060295DCu   // animations de textures (PROGRAM.005) : 16 octets par carte, docs/animation_textures.md
#define NB_TEXTURES_JEU 512

uint32_t salle_ram_entrees;
int salle_ram_salle;
int salle_ram_globale = -1;

// RAM haute en direct ; page prêtée (saturn_rt.h, jamais les données de carte) : sa page rendue.
// n : octets lus à partir de a. Outil du construire : relevés pour l'empreinte du fichier de salle, exactement ceux-là (avec 4
// octets par appel, le délai de la table des scènes, jamais lu ici, était compté : 042_05 et 042_12 en secours, empreinte).
// F3b (OPTI_RAM_MOTS, saturn_ram.h) : pointeur sur la RAM rangée en mots ; hi() rend l'adresse hôte de l'octet a.
#if OPTI_RAM_MOTS
#define SALLE_ZEROS_ALIGNES __attribute__((aligned(4)))   // adresse hôte = pointeur ^ 3 : reste dans le tableau
#else
#define SALLE_ZEROS_ALIGNES
#endif
static const ram8 *hi_n(uint32_t a, uint32_t n) {
#ifdef SALLE_LUES
	salle_lue(a, n);
#else
	(void)n;
#endif
	if (saturn_pretee(a)) {
		const ram8 *p = saturn_page_rendue(a);
		static const ram8 zeros[4] SALLE_ZEROS_ALIGNES;
		return p ? p : zeros;
	}
	return SATURN_HI + (a - 0x06000000u);
}
static const uint8_t *hi(uint32_t a) { return RAM_P8(hi_n(a, 1)); }   // un octet
static int32_t h16(uint32_t a) { const ram8 *p = hi_n(a, 2); return (int16_t)RAM_L16(p); }
static uint32_t H16(uint32_t a) { const ram8 *p = hi_n(a, 2); return RAM_L16(p); }
static uint32_t H32(uint32_t a) { return (H16(a) << 16) | H16(a + 2); }

static uint32_t racine64(uint64_t x) {
#ifdef ARM9
	return (uint32_t)sqrt64((long long)x);
#else
	uint64_t r = 0, b = 1ull << 62;
	while (b > x)
		b >>= 2;
	while (b) {
		if (x >= r + b) {
			x -= r + b;
			r = (r >> 1) + b;
		} else
			r >>= 1;
		b >>= 2;
	}
	return (uint32_t)r;
#endif
}

// a / b (b > 0, quotient sur 32 bits) : diviseur matériel de la DS (libnds div64), la division 64 bits logicielle du
// compilateur coûtant des centaines de cycles.
static int32_t division(int64_t a, int32_t b) {
#ifdef ARM9
	return div64(a, b);
#else
	return (int32_t)(a / b);
#endif
}

// Arrondi de a / 2^n au plus proche (moitiés vers +infini).
static int32_t arrondi(int64_t a, int n) { return (int32_t)((a + (1ll << (n - 1))) >> n); }

// --- 1. Faces (carte_data.faces_monde et faces_type) --------------------------------------------------------------------
// Pendant la construction, un DsvQuad garde la face brute : texture = n° de texture du jeu, drapeaux = attribut du jeu (bits 0-8,
// déjà dans texture, remplacés par le niveau d'ombrage : bits 6-7 de l'octet +6 de la face, 0x06019254),
// s = sommets en unités du jeu (avant l'échange x/z).

// Type à sommets directs (portes, piliers : carte_data.sommets_directs) : une coordonnée n'est pas un multiple de 12.
static bool sommets_directs(uint32_t v) {
	for (int m = 0; m < 2; m++) {
		int n = H16(v);
		for (int i = 0; i < 3 * n; i++)
			if (h16(v + 2 + 2 * i) % 12)
				return true;
		v += 2 + 6 * n;
	}
	return false;
}

typedef struct {
	uint32_t v, ax, f;     // sommets, coordonnées, faces (après le mot de tête)
	int32_t p[3];          // position
	int k;                 // facteur des sommets directs (4 pour le décor, 1 pour un modèle)
} Maillages;

// Faces des deux maillages dans q (NULL : compte seulement) ; idx reçoit les 4 n° de sommet de chaque face (bit 7 : 2e
// maillage), si non NULL ; n1 (si non NULL) reçoit le nombre de faces du 1er maillage (les premières de q).
static int faces(const Maillages *m, DsvQuad *q, uint8_t *idx, int *n1) {
	uint32_t v = m->v, ax = m->ax, f = m->f;
	bool direct = sommets_directs(v);
	int nb = 0;
	for (int mm = 0; mm < 2; mm++) {
		int ns = H16(v);
		uint32_t axes[3];                    // listes X, Y, Z du maillage : [n][n octets signés]
		if (!direct)
			for (int k = 0; k < 3; k++) {
				axes[k] = ax;
				ax += 1 + hi(ax)[0];
			}
		for (;;) {
			uint32_t attr = H16(f);
#if OPTI_RAM_MOTS
			// 4 octets à la suite (f + 2 : peuvent chevaucher deux mots) : copie dans l'ordre Saturn
			const ram8 *s4 = hi_n(f + 2, 4);
			const uint8_t s[4] = { RAM_O8(s4), RAM_O8(s4 + 1), RAM_O8(s4 + 2), RAM_O8(s4 + 3) };
#else
			const uint8_t *s = hi_n(f + 2, 4);
#endif
			if (s[0] < ns && s[1] < ns && s[2] < ns && s[3] < ns) {
				if (q) {
					DsvQuad *d = &q[nb];
					d->texture = attr & 0x1FF;
					d->drapeaux = (u16)((attr & ~0x1FFu) | (hi(f + 6)[0] >> 6));
					for (int c = 0; c < 4; c++)
						for (int k = 0; k < 3; k++) {
							int32_t x = h16(v + 2 + 6 * s[c] + 2 * k);
							d->s[c][k] = (int16_t)(m->p[k] + (direct ? m->k * x : 4 * (int8_t)hi(axes[k] + 1 + x / 12)[0]));
						}
				}
				if (idx) {
					bool fige = false;
					for (int c = 0; c < 4; c++)
						fige |= s[c] >= 0x7F;
					for (int c = 0; c < 4; c++)
						idx[4 * nb + c] = fige ? 0xFF : (uint8_t)(s[c] | (mm ? 0x80 : 0));
				}
				nb++;
			}
			f += 8;
			if (attr & 0x8000)
				break;
		}
		if (!mm && n1)
			*n1 = nb;
		v += 2 + 6 * ns;
	}
	return nb;
}

// Objet du décor de la salle (table A, 8 octets : x/4, y/4, z/4, type ; fin quand x < 0), lu comme 0x06017894 le recopie en
// entité 0x060E4F00 : position << 2 sur 16 bits, type & 0x7FFF, sommets +0, faces +4, coordonnées +8/+10 de l'entrée du type.
static bool maillages_objet(uint32_t p, uint32_t c, Maillages *m) {
	if (h16(p) < 0)
		return false;
	uint32_t r = c + 16 * (H16(p + 6) & 0x7FFF);
	m->v = c + 2 * H16(r);
	m->ax = c + H32(r + 8);
	m->f = c + 2 * H16(r + 4) + 2;
	for (int k = 0; k < 3; k++)
		m->p[k] = (int16_t)(h16(p + 2 * k) << 2);
	m->k = 4;
	return true;
}

static void maillages_type(uint32_t c, int t, Maillages *m) {
	uint32_t r = c + 16 * t;
	m->v = c + 2 * H16(r);
	m->ax = c + H32(r + 8);
	m->f = c + 2 * H16(r + 4) + 2;
	m->p[0] = m->p[1] = m->p[2] = 0;
	m->k = 1;
}

// Type avec un modèle 3D (carte_data.a_maillage) : indexé, ou direct (portes, plateformes, piliers).
// Le type 0 en est un (sommets juste après la table des types) : brique de 066_00 = acteur de type 0, dessinée par la Saturn
// (dump OBJETMANQUANT066 : objet 0x060DF200, faces 0x0606BD82).
static bool a_maillage(uint32_t c, int t) {
	return t >= 0 && t < (int)(H16(c) / 8) && H16(c + 16 * t) != 0;
}

// Acteur p (12 octets de la table de la salle) avec un modèle. Type 0 : seulement de famille 1 ou 2 (+8 bits 0x0C00,
// chargeur_de_salle.md §4 : 0 = sans modèle) ; les 330 acteurs de type 0 de famille 0 (PNJ : Jack de 043_06, script 67) sont
// des sprites. 13 de famille 1 ou 2 sur les 812 salles, dont la brique de 066_00 (0x189B).
static bool acteur_modele(uint32_t c, uint32_t p) {
	int t = H16(p);
	return a_maillage(c, t) && (t || (H16(p + 8) & 0x0C00));
}

// --- 2. Faces superposées -------------------------------------------------------------
// Le VDP1 dessine dans l'ordre du tri du jeu (peintre) : une face posée sur une autre, dans le même plan, la recouvre. Le
// tampon de profondeur de la DS les ferait scintiller : celle que le jeu dessine après est avancée vers la caméra
// (rang x 1,5 unité le long de VERS_CAMERA). Deux faces exactement à égalité dans le tri : la plus tardive passe dessus
// (l'export tranche au hasard de l'arrondi des flottants, souvent sur les murs en diagonale).
// Même plan : plans à PLAN_MEME au plus. Au-delà, le tampon de profondeur départage les deux faces (pas du tampon de la DS :
// d^2 / (PRES x 2^15) = 0,48 unité à d = 1000, rendu.c PRES 64) ; les compter superposées les avançait de rang x d / 128
// (rendu.c dessiner_rangs) : rampes de l'escalier de 008_00 (e377 / e378, rang 6) passées devant les marches [testé Aru].
#define PLAN_MEME 128                                // 0,5 unité x 256 (TOL_PLAN du vérificateur des salles)

#define Q 12                                         // virgule fixe des directions
static const int32_t VERS_CAMERA[3] = { 2618, 1751, 2618 };   // (0,6392 ; 0,4276 ; 0,6392) x 4096

typedef struct {
	int16_t n[3];        // normale unitaire (x 2^14), 0 si face dégénérée
	uint16_t rang;       // nombre de faces recouvertes en dessous
	int32_t d;           // distance du plan à l'origine (x 256 unités)
	int32_t cle;         // profondeur du tri du jeu (x 256)
} Plan;


// Faces posées pendant la construction (separer) : face du type (unités du jeu, coordonnées du type) + pose de l'objet, refaite
// à la demande. Plan d'une face posée (audit RAM, docs/ram.md : 10 o au lieu de 16) : une pose
// est une translation, la normale est celle de la face du type (plan() part des différences de sommets) : une par face de type ;
// d (même calcul que plan() sur la face posée), cle et rang par face posée, en fin de tampon. Les boîtes des faces de type sont
// refaites par mini / maxi (comparer, seulement pour les paires dans le même plan).
typedef struct {
	const DsvQuad *types;
	const uint32_t *entrees;      // DSV_DECOR (rang à 0 pendant separer)
	const int16_t (*poses)[3];    // unités du jeu, avant l'échange x/z
	int32_t *cles;                // profondeur du tri du jeu de chaque face posée
	uint16_t *rangs;              // rang de chaque face posée
	int32_t *ds;                  // distance du plan à l'origine de chaque face posée (x 256)
	const int16_t (*normales)[3]; // normale de chaque face de type
} Poses;
static const Poses *poses_cour;
static void monde(int i, DsvQuad *f) {
	uint32_t e = poses_cour->entrees[i];
	const DsvQuad *t = &poses_cour->types[DSV_DECOR_QUAD(e)];
	const int16_t *p = poses_cour->poses[DSV_DECOR_POSE(e)];
	f->texture = t->texture;
	f->drapeaux = t->drapeaux;
	for (int c = 0; c < 4; c++)
		for (int k = 0; k < 3; k++)
			f->s[c][k] = (int16_t)(t->s[c][k] + p[k]);   // comme faces() : position + sommet, sur 16 bits
}
static int32_t seau_de(int i) { return (poses_cour->ds[i] + 512) >> 10; }   // comme seau()

static void plan(const DsvQuad *f, Plan *p) {
	int64_t u[3], v[3], n[3];
	for (int k = 0; k < 3; k++) {
		u[k] = f->s[1][k] - f->s[0][k];
		v[k] = f->s[2][k] - f->s[0][k];
	}
	n[0] = u[1] * v[2] - u[2] * v[1];
	n[1] = u[2] * v[0] - u[0] * v[2];
	n[2] = u[0] * v[1] - u[1] * v[0];
	uint64_t l2 = (uint64_t)(n[0] * n[0]) + (uint64_t)(n[1] * n[1]) + (uint64_t)(n[2] * n[2]);
	p->n[0] = p->n[1] = p->n[2] = 0;
	p->d = 0;
	if (l2 == 0)
		return;
	if (n[0] < 0 || (n[0] == 0 && (n[1] < 0 || (n[1] == 0 && n[2] < 0))))
		for (int k = 0; k < 3; k++)
			n[k] = -n[k];
	// norme : n mis à l'échelle pour que n^2 soit entre 2^58 et 2^62 (précision de la racine entière)
	int r = 0;
	while (l2 >> 62) {
		l2 >>= 2;
		r--;
	}
	while (!(l2 >> 58)) {
		l2 <<= 2;
		r++;
	}
	uint32_t l = racine64(l2);
	int64_t d = 0;
	for (int k = 0; k < 3; k++) {
		int64_t c = r >= 0 ? n[k] * (1ll << r) : n[k] >> -r;
		p->n[k] = (int16_t)division(c << 14, (int32_t)l);
		d += (int64_t)p->n[k] * f->s[0][k];
	}
	p->d = arrondi(d, 6);                            // x 2^14 -> x 256
}

static int32_t cle_tri(const DsvQuad *f) {
	int32_t z[4], mi = 0x7FFFFFFF, ma = -0x7FFFFFFF - 1;
	int64_t somme = 0;
	for (int c = 0; c < 4; c++) {
		int32_t a = 0;
		for (int k = 0; k < 3; k++)
			a -= f->s[c][k] * VERS_CAMERA[k];
		z[c] = a >> (Q - 8);
		somme += z[c];
		if (z[c] < mi) mi = z[c];
		if (z[c] > ma) ma = z[c];
	}
	switch ((f->drapeaux >> 10) & 3) {
	case 1: return ma;
	case 2: return mi;
	case 3: return 0x7FFFFFFF;
	default: return (int32_t)(somme / 4);
	}
}

static int16_t mini(const DsvQuad *f, int k) {
	int16_t m = f->s[0][k];
	for (int c = 1; c < 4; c++) if (f->s[c][k] < m) m = f->s[c][k];
	return m;
}
static int16_t maxi(const DsvQuad *f, int k) {
	int16_t m = f->s[0][k];
	for (int c = 1; c < 4; c++) if (f->s[c][k] > m) m = f->s[c][k];
	return m;
}

static int par_seau(const void *a, const void *b) {
	int i = *(const uint16_t *)a, j = *(const uint16_t *)b;
	int32_t si = seau_de(i), sj = seau_de(j);
	if (si != sj)
		return si < sj ? -1 : 1;
	return i - j;
}

// Vrai si les faces posées i et j sont superposées dans le même plan (bi : boîte de la face de type de i).
static bool superposees(int i, const int16_t *bi, int j) {
	if (abs(poses_cour->ds[i] - poses_cour->ds[j]) > PLAN_MEME)
		return false;
	uint32_t ei = poses_cour->entrees[i], ej = poses_cour->entrees[j];
	const int16_t *na = poses_cour->normales[DSV_DECOR_QUAD(ei)], *nb = poses_cour->normales[DSV_DECOR_QUAD(ej)];
	if ((int32_t)na[0] * nb[0] + (int32_t)na[1] * nb[1] + (int32_t)na[2] * nb[2] < 268166578)   // 0,999 x 2^28
		return false;
	// recouvrement dans le plan : boîtes projetées sur les deux axes autres que celui de la plus grande composante de la
	// normale (plan à 45° : sinon ni x ni z testés, et des faces côte à côte comptent comme superposées). Testé avant
	// l'égalité des faces : boîte du type + pose, sans refaire les faces.
	int dom = 0;
	for (int k = 1; k < 3; k++)
		if (abs(na[k]) > abs(na[dom]))
			dom = k;
	const DsvQuad *qj = &poses_cour->types[DSV_DECOR_QUAD(ej)];
	const int16_t *pi = poses_cour->poses[DSV_DECOR_POSE(ei)], *pj = poses_cour->poses[DSV_DECOR_POSE(ej)];
	for (int k = 0; k < 3; k++) {
		if (k == dom)
			continue;
		int16_t jmin = mini(qj, k), jmax = maxi(qj, k);   // boîte de la face de type de j, refaite (pas de table : RAM)
		if (!((int16_t)(bi[k] + pi[k]) < (int16_t)(jmax + pj[k]) - 1 && (int16_t)(jmin + pj[k]) < (int16_t)(bi[3 + k] + pi[k]) - 1))
			return false;
	}
	const DsvQuad *ti = &poses_cour->types[DSV_DECOR_QUAD(ei)], *tj = &poses_cour->types[DSV_DECOR_QUAD(ej)];
	if (ti->texture == tj->texture && ti->drapeaux == tj->drapeaux) {   // même face au même endroit : même image, pas de rang
		DsvQuad fi, fj;
		monde(i, &fi);
		monde(j, &fj);
		if (!memcmp(fi.s, fj.s, sizeof(fi.s)))
			return false;
	}
	return true;
}

// j dessiné avant i par le jeu (clé plus grande = plus loin ; à égalité, la plus tardive dans la liste passe dessus).
static bool dessous(int j, int i) {
	int32_t ci = poses_cour->cles[i], cj = poses_cour->cles[j];
	return cj > ci || (cj == ci && j < i);
}
static int par_dessous(const void *a, const void *b) {
	int i = *(const uint16_t *)a, j = *(const uint16_t *)b;
	return dessous(i, j) ? -1 : dessous(j, i) ? 1 : 0;
}
// premier indice de ordre[0..m) (trié par seau) dont le seau est >= s
static int seau_debut(const uint16_t *ordre, int m, int32_t s) {
	int a = 0, b = m;
	while (a < b) {
		int c = (a + b) / 2;
		if (seau_de(ordre[c]) < s)
			a = c + 1;
		else
			b = c;
	}
	return a;
}

// travail : 2 x n mots (taille_separer) ; cles, ds, rangs et normales dans poses_cour.
static size_t taille_separer(int n) { return n * 2 * sizeof(uint16_t); }

// Rang d'une face = longueur de la plus longue suite de faces superposées dessinées avant elle (1 de plus que la plus haute
// de celles qu'elle recouvre). Faces prises dans l'ordre du dessin du jeu (de dessous à dessus) : le rang de chaque face du
// dessous est final quand on la lit ; un seul passage. Voisines : faces des seaux s - 1 à s + 1 (seaux de 4 unités, plans à PLAN_MEME au plus).
static int separer(int n, uint16_t *travail) {   // renvoie le nombre de faces de ordre (travail)
	uint16_t *ordre = travail;                       // faces non dégénérées, par seau
	uint16_t *dessin = ordre + n;                    // les mêmes, de dessous à dessus
	int m = 0;
	for (int i = 0; i < n; i++) {
		DsvQuad f;
		monde(i, &f);
		poses_cour->cles[i] = cle_tri(&f);
		poses_cour->rangs[i] = 0;
		uint32_t e = poses_cour->entrees[i];
		const int16_t *nn = poses_cour->normales[DSV_DECOR_QUAD(e)];
		int64_t d = 0;
		for (int k = 0; k < 3; k++)
			d += (int64_t)nn[k] * f.s[0][k];             // comme plan() sur la face posée
		poses_cour->ds[i] = (nn[0] | nn[1] | nn[2]) ? arrondi(d, 6) : 0;
		if (nn[0] | nn[1] | nn[2])
			ordre[m++] = i;
	}
	qsort(ordre, m, sizeof(uint16_t), par_seau);
	memcpy(dessin, ordre, m * sizeof(uint16_t));
	qsort(dessin, m, sizeof(uint16_t), par_dessous);
	uint16_t *rg = poses_cour->rangs;
	for (int a = 0; a < m; a++) {
		int i = dessin[a];
		const int32_t s = seau_de(i);
		const int debut = seau_debut(ordre, m, s - 1), fin = seau_debut(ordre, m, s + 2);
		const DsvQuad *qi = &poses_cour->types[DSV_DECOR_QUAD(poses_cour->entrees[i])];
		int16_t bi[6];                               // boîte de la face de type de i (min x y z, max x y z)
		for (int k = 0; k < 3; k++) {
			bi[k] = mini(qi, k);
			bi[3 + k] = maxi(qi, k);
		}
		for (int b = debut; b < fin; b++) {
			int j = ordre[b];
			if (j != i && rg[j] + 1 > rg[i] && dessous(j, i) && superposees(i, bi, j))
				rg[i] = rg[j] + 1;
		}
	}
	return m;
}

// Modèles d'acteurs posés contre le décor (rideau de 068_03 ; anneaux de 066_00) : une face opaque du modèle, à la place de
// la table de l'acteur, dans le plan d'une face du décor qu'elle recouvre. Le jeu les trie avec le décor (clé de profondeur,
// 0x06019254) ; le tampon de profondeur de la DS les ferait scintiller. Le modèle est marqué (DsvModele.dessus) et dessiné un
// peu plus près de l'oeil (rendu.c) : l'acteur passe toujours dessus. Marque par face gardée dans uv[0][0] jusqu'à quad_ds.
// Modèle direct (porte, plateforme : sommets relus en RAM à chaque image) : sauté, ceux du fichier ne disent pas où il sera.
static void separer_acteurs(DsvQuad *q, int ntd, uint32_t pa, const uint8_t *avec_modele, const DsvModele *mod,
                            const uint16_t *ordre, int m) {
	for (uint32_t p = pa; H16(p) != 0xFFFF; p += 12) {
		int t = H16(p);
		if (!acteur_modele(H32(TABLE_C), p) || !(avec_modele[t >> 3] & (1 << (t & 7))) || (H16(p + 10) & 0x40))
			continue;
		int k_mod = 0;
		for (int u = 0; u < t; u++)
			if (avec_modele[u >> 3] & (1 << (u & 7)))
				k_mod++;
		const int16_t P[3] = { (int16_t)(h16(p + 2) * 4), (int16_t)(h16(p + 4) * 4), (int16_t)(h16(p + 6) * 4) };   // repère du jeu
		for (int k = mod[k_mod].debut; k < mod[k_mod].debut + mod[k_mod].nombre; k++) {
			DsvQuad *mq = &q[k];
			if (mq->uv[0][1])
				break;                                   // modèle direct
			if ((mq->drapeaux & 0x1200) || ((mq->drapeaux >> 10) & 3) == 3)
				continue;                                // semi-transparente, fond
			DsvQuad f = *mq;
			for (int c = 0; c < 4; c++)
				for (int a = 0; a < 3; a++)
					f.s[c][a] = (int16_t)(mq->s[c][a] + P[a]);
			Plan pl;
			plan(&f, &pl);
			if (!(pl.n[0] | pl.n[1] | pl.n[2]))
				continue;
			const int32_t s = (pl.d + 512) >> 10;
			int dom = 0;
			for (int a = 1; a < 3; a++)
				if (abs(pl.n[a]) > abs(pl.n[dom]))
					dom = a;
			int16_t bmin[3], bmax[3];
			for (int a = 0; a < 3; a++) {
				bmin[a] = mini(&f, a);
				bmax[a] = maxi(&f, a);
			}
			int rang = mq->uv[0][0];
			for (int b = seau_debut(ordre, m, s - 1), fin = seau_debut(ordre, m, s + 2); b < fin; b++) {
				int j = ordre[b];
				if (rang || abs(poses_cour->ds[j] - pl.d) > 6 * 256)
					continue;
				uint32_t ej = poses_cour->entrees[j];
				const int16_t *nb = poses_cour->normales[DSV_DECOR_QUAD(ej)];
				if ((int32_t)pl.n[0] * nb[0] + (int32_t)pl.n[1] * nb[1] + (int32_t)pl.n[2] * nb[2] < 268166578)
					continue;
				const DsvQuad *qj = &poses_cour->types[DSV_DECOR_QUAD(ej)];
				const int16_t *pj = poses_cour->poses[DSV_DECOR_POSE(ej)];
				bool recouvre = true;
				for (int a = 0; a < 3 && recouvre; a++)
					if (a != dom)
						recouvre = bmin[a] < (int16_t)(maxi(qj, a) + pj[a]) - 1 && (int16_t)(mini(qj, a) + pj[a]) < bmax[a] - 1;
				if (recouvre)
					rang = 1;
			}
			mq->uv[0][0] = (int16_t)rang;
		}
	}
}

// --- Faces cachées découpées ---------------------------------------------------------------------------------------
// Deux faces du décor dans le même plan qui se recouvrent : le VDP1 peint l'une puis l'autre (ordre de la clé, caméra du
// gameplay figée : ordre fixe, celui de separer), la DS les trouve à la même profondeur et le gagnant change avec les arrondis
// (z-fight : seuil de la porte CC de 011_00 / 078_00, sol e1641 sur la face noire e2147). Ici, à la construction, la partie
// de la face du dessous que recouvre une face peinte après elle, opaque (salle_texture_opaque), visible de la caméra et pas
// « fond », est retirée : l'image Saturn est la même et plus rien ne se superpose. Cas traités : faces rectangulaires dans un
// plan perpendiculaire à un axe (sols, murs) ; face entièrement couverte : supprimée ; reste rectangulaire : face raccourcie
// (nouveau quad après les modèles, texture recoupée) ; autre reste : face gardée (rang de separer).

// Face posée rectangulaire, perpendiculaire à l'axe *ax ; r : bornes (min, max) sur les axes u puis v (u < v, autres que *ax).
static bool rectangle(const DsvQuad *f, int *ax, int16_t r[4]) {
	int a = -1;
	for (int k = 0; k < 3 && a < 0; k++)
		if (f->s[0][k] == f->s[1][k] && f->s[0][k] == f->s[2][k] && f->s[0][k] == f->s[3][k])
			a = k;
	if (a < 0)
		return false;
	const int u = a == 0 ? 1 : 0, v = a == 2 ? 1 : 2;
	for (int c = 0; c < 4; c++) {                    // arêtes parallèles aux axes
		const int d = (c + 1) & 3;
		if (f->s[c][u] != f->s[d][u] && f->s[c][v] != f->s[d][v])
			return false;
	}
	r[0] = mini(f, u); r[1] = maxi(f, u); r[2] = mini(f, v); r[3] = maxi(f, v);
	*ax = a;
	return r[0] < r[1] && r[2] < r[3];
}

// Face vue de la caméra du gameplay (test de face arrière du jeu, attribut bit 13 : double, bit 14 : sens inversé ; direction
// VERS_CAMERA, composantes positives : sens donné par le signe de la normale n sur l'axe du plan). Sens lu sur les sols du
// décor (vus d'en haut par construction) : n > 0 avec le bit 14, n < 0 sans (sol e1641 / face noire e2147 de 011_00).
static bool vue_camera(const DsvQuad *f, int a) {
	if (f->drapeaux & 0x2000)
		return true;
	const int u = a == 0 ? 1 : 0, v = a == 2 ? 1 : 2;
	int64_t n = (int64_t)(f->s[1][u] - f->s[0][u]) * (f->s[2][v] - f->s[0][v])
	          - (int64_t)(f->s[1][v] - f->s[0][v]) * (f->s[2][u] - f->s[0][u]);
	if (a == 1)
		n = -n;                                      // (u, v, a) = (x, z, y) : repère indirect
	return (n > 0) == ((f->drapeaux & 0x4000) != 0);
}

// Face posée j : 0 gardée, 1 raccourcie (bornes dans r), 2 supprimée (entièrement couverte).
static int decouper(int j, const uint16_t *ordre, int m, int fichier, int16_t r[4]) {
	DsvQuad fj;
	monde(j, &fj);
	int aj, etat = 0;
	if (((fj.drapeaux >> 10) & 3) == 3 || !rectangle(&fj, &aj, r))
		return 0;
	const int32_t s = seau_de(j);
	for (int b = seau_debut(ordre, m, s - 1), fin = seau_debut(ordre, m, s + 2); b < fin && etat != 2; b++) {
		const int i = ordre[b];
		if (i == j || !dessous(j, i))
			continue;
		DsvQuad fi;
		monde(i, &fi);
		int ai;
		int16_t ri[4];
		if ((fi.drapeaux & 0x1200) || ((fi.drapeaux >> 10) & 3) == 3 || !rectangle(&fi, &ai, ri) || ai != aj
		    || fi.s[0][ai] != fj.s[0][aj])
			continue;
		if (!(ri[0] < r[1] && r[0] < ri[1] && ri[2] < r[3] && r[2] < ri[3]))
			continue;                                // pas de recouvrement (ou déjà retiré)
		if (!vue_camera(&fi, ai) || !salle_texture_opaque(fichier, fi.texture))
			continue;
		const bool cu = ri[0] <= r[0] && ri[1] >= r[1], cv = ri[2] <= r[2] && ri[3] >= r[3];
		if (cu && cv)
			etat = 2;
		else if (cv && ri[0] <= r[0])
			r[0] = ri[1], etat = 1;
		else if (cv && ri[1] >= r[1])
			r[1] = ri[0], etat = 1;
		else if (cu && ri[2] <= r[2])
			r[2] = ri[3], etat = 1;
		else if (cu && ri[3] >= r[3])
			r[3] = ri[2], etat = 1;
	}
	return etat;
}

// Quad raccourci de la face posée j (coordonnées du type, pose ôtée) : chaque sommet garde son coin, bornes de rect ; texture :
// fraction (x 4096) de l'image de la face d'origine à ce coin, dans uv (lue par quad_ds).
static void raccourcir(int j, const int16_t r[4], DsvQuad *d) {
	DsvQuad f;
	monde(j, &f);
	int a;
	int16_t r0[4];
	rectangle(&f, &a, r0);
	const int u = a == 0 ? 1 : 0, v = a == 2 ? 1 : 2;
	const int16_t *p = poses_cour->poses[DSV_DECOR_POSE(poses_cour->entrees[j])];
	*d = f;
	for (int c = 0; c < 4; c++) {
		d->s[c][u] = f.s[c][u] == r0[0] ? r[0] : r[1];
		d->s[c][v] = f.s[c][v] == r0[2] ? r[2] : r[3];
	}
	for (int c = 0; c < 4; c++) {
		// UV_COINS : u de s0 vers s3, v de s0 vers s1
		for (int k = 0; k < 2; k++) {
			const int e = k == 0 ? 3 : 1;
			int64_t num = 0, den = 0;
			for (int x = 0; x < 3; x++) {
				const int64_t l = f.s[e][x] - f.s[0][x];
				num += (int64_t)(d->s[c][x] - f.s[0][x]) * l;
				den += l * l;
			}
			d->uv[c][k] = (int16_t)(den ? num * 4096 / den : 0);
		}
	}
	for (int c = 0; c < 4; c++)
		for (int x = 0; x < 3; x++)
			d->s[c][x] = (int16_t)(d->s[c][x] - p[x]);
}

// --- Faces superposées découpées au même contour -------------------------------------------------------------------
// Faite au construire seulement (vérificateur des salles, ZONE_HORS_DS) : la DS charge les salles déjà découpées
// (salle_fichier.h). Compilé pour la DS, ce code et la virgule flottante de libgcc (DarkSaviorDS.map : ~4 Ko pour libgcc)
// faisaient passer la RAM libre affichée de 102 à 88-93 Ko [testé Aru] ; ils restent hors
// de la DS ; une salle construite en secours sur la DS garde decouper (rectangles) et le rang de separer.
#ifdef ZONE_HORS_DS
#include <math.h>
// Le VDP1 peint une face posée sur une autre du même plan après elle : elle passe dessus. La DS a un tampon de profondeur ;
// son test « égal » (POLYGON_ATTR bit 14, rendu.c POLY_EGAL) ne donne la même profondeur aux deux faces que si elles ont les
// mêmes sommets [testé Aru : sols de mêmes sommets nets ; grille e979 sur la caisse e1476 de 011_00 et tableau e278 de 068_01,
// sommets différents, en lignes]. Ici, à la construction, les faces d'un même plan qui se recouvrent (groupe de superposees)
// sont coupées en zones : chaque zone est un polygone, avec la pile des faces qui la couvrent, de la première peinte à la
// dernière (ordre de separer). Chaque face est remplacée par ses morceaux (un par zone qu'elle couvre, en quads), tous aux
// sommets de la zone : rang = place dans la pile. rendu.c dessine le rang 0 normalement, puis chaque rang suivant en test égal,
// sans aucun décalage. Faces semi-transparentes et « fond » : à part (rang de separer, DECALAGE_TRANSP).
// Sommets des zones arrondis à l'unité du jeu (les mêmes pour toutes les faces de la zone) ; texture : fraction de l'image de
// la face à chaque sommet (inverse de la correspondance des coins du VDP1), dans uv jusqu'à quad_ds (comme raccourcir).
#define DECOUPE_SOMMETS 24
#define DECOUPE_PILE (DSV_DECOR_RANGS - 1)
#define DECOUPE_ZONES 4096                           // par groupe ; au-delà : groupe laissé entier
// Morceaux par face d'un groupe : 99 % des 9 747 groupes des 812 salles font 6,7 au plus ; 25 groupes de 9 à 15 faces (cavernes 018, 029,
// 040, 072, 094 ; 048, 091, 099) en font jusqu'à 161 : 018_00 passait de 287 faces à 2 492 morceaux, au-delà des 6 144 sommets du
// moteur 3D (le décor et Garian n'étaient plus dessinés). Au-delà de 8, le groupe reste entier (rang de separer).
#define DECOUPE_RATIO 8
#define DECOUPE_EPS (1.0 / 16)                       // aire en unités du jeu au carré : en dessous, zone ignorée
typedef struct { double p[DECOUPE_SOMMETS][2]; int n; } Poly;
typedef struct { Poly g; int nf; uint16_t pile[DECOUPE_PILE]; } Zone;
int salle_ram_morceaux, salle_ram_groupes_entiers, salle_ram_groupes_contour;
int salle_ram_coutures;
// Découpe au contour (decouper_contour, plus bas) : 0 aucune (groupes refusés laissés entiers, comme avant) ; 1 groupes refusés par
// les zones (cavernes : DECOUPE_RATIO) ; 2 tous les groupes (essai au viewer, à comparer aux zones).
#define DECOUPE_CONTOUR 1
// Morceaux par face au plus pour la découpe au contour (au-delà : groupe laissé entier).
#define DECOUPE_CONTOUR_RATIO 8
// Retrait (unités du jeu) du contour de la face du dessus avant de l'ôter de celle du dessous : 0 = coupe exacte ; > 0 = la face du
// dessous passe encore sous le bord de celle du dessus sur cette largeur (fentes d'arrondi bouchées, z-fight sur ce bord seulement).
#define DECOUPE_CONTOUR_RETRAIT 0.0
static int contour_fichier;   // n° de fichier de la carte (salle_texture_opaque), posé par salle_ram_construire
static bool contour_fait;     // dernier groupe fait au contour : rangs de separer gardés (faces exclues : transparentes, « fond »)

static double aire_poly(const Poly *a) {
	double s = 0;
	for (int i = 0; i < a->n; i++) {
		const int j = (i + 1) % a->n;
		s += a->p[i][0] * a->p[j][1] - a->p[j][0] * a->p[i][1];
	}
	return s / 2;
}
// Garde le côté gauche (gauche = 1) ou droit de la droite a -> b ; faux si trop de sommets.
static bool couper_poly(const Poly *in, const double *a, const double *b, int gauche, Poly *out) {
	out->n = 0;
	for (int i = 0; i < in->n; i++) {
		const double *p = in->p[i], *r = in->p[(i + 1) % in->n];
		double sp = (b[0] - a[0]) * (p[1] - a[1]) - (b[1] - a[1]) * (p[0] - a[0]);
		double sr = (b[0] - a[0]) * (r[1] - a[1]) - (b[1] - a[1]) * (r[0] - a[0]);
		if (!gauche) { sp = -sp; sr = -sr; }
		if (out->n + 2 > DECOUPE_SOMMETS)
			return false;
		if (sp >= 0) { out->p[out->n][0] = p[0]; out->p[out->n][1] = p[1]; out->n++; }
		if ((sp >= 0) != (sr >= 0)) {
			const double t = sp / (sp - sr);
			out->p[out->n][0] = p[0] + t * (r[0] - p[0]);
			out->p[out->n][1] = p[1] + t * (r[1] - p[1]);
			out->n++;
		}
	}
	return true;
}
static bool inter_poly(const Poly *p, const Poly *t, Poly *out) {   // t dans le sens direct
	Poly a = *p, c;
	for (int e = 0; e < t->n && a.n; e++) {
		if (!couper_poly(&a, t->p[e], t->p[(e + 1) % t->n], 1, &c))
			return false;
		a = c;
	}
	*out = a;
	return true;
}
// p moins t : morceaux convexes ajoutés à (*l)[*nl] (place *cap, agrandie) ; faux si trop de sommets ou plus de mémoire.
static bool moins_poly(const Poly *p, const Poly *t, Poly **l, int *nl, int *cap) {
	Poly cur = *p, dehors, dedans;
	for (int e = 0; e < t->n && cur.n; e++) {
		if (!couper_poly(&cur, t->p[e], t->p[(e + 1) % t->n], 0, &dehors)
		    || !couper_poly(&cur, t->p[e], t->p[(e + 1) % t->n], 1, &dedans))
			return false;
		if (dehors.n >= 3 && aire_poly(&dehors) > DECOUPE_EPS) {
			if (*nl == *cap) {
				int c = *cap ? 2 * *cap : 64;
				Poly *n = realloc(*l, c * sizeof(Poly));
				if (!n)
					return false;
				*l = n; *cap = c;
			}
			(*l)[(*nl)++] = dehors;
		}
		cur = dedans;
		if (cur.n < 3 || aire_poly(&cur) <= DECOUPE_EPS)
			break;
	}
	return true;
}
static bool zone_ajouter(Zone **z, int *nz, int *cap, const Poly *g, const uint16_t *pile, int nf) {
	if (*nz == DECOUPE_ZONES || nf > DECOUPE_PILE)
		return false;
	if (*nz == *cap) {
		int c = *cap ? 2 * *cap : 64;
		Zone *n = realloc(*z, c * sizeof(Zone));
		if (!n)
			return false;
		*z = n; *cap = c;
	}
	Zone *d = &(*z)[(*nz)++];
	d->g = *g;
	d->nf = nf;
	memcpy(d->pile, pile, nf * sizeof(uint16_t));
	return true;
}

// Face posée f projetée sur les axes a0, a1 : polygone dans le sens direct, sommets doublés retirés ; *sens = -1 si la face
// était dans l'autre sens. Faux : face plate dans ce plan.
static bool face_poly(int f, int a0, int a1, Poly *t, int *sens) {
	DsvQuad q;
	monde(f, &q);
	t->n = 0;
	for (int c = 0; c < 4; c++) {
		const double x = q.s[c][a0], y = q.s[c][a1];
		if (t->n && t->p[t->n - 1][0] == x && t->p[t->n - 1][1] == y)
			continue;
		t->p[t->n][0] = x; t->p[t->n][1] = y; t->n++;
	}
	if (t->n > 1 && t->p[t->n - 1][0] == t->p[0][0] && t->p[t->n - 1][1] == t->p[0][1])
		t->n--;
	const double a = t->n >= 3 ? aire_poly(t) : 0;
	if (a > -DECOUPE_EPS && a < DECOUPE_EPS)
		return false;
	*sens = a > 0 ? 1 : -1;
	if (a < 0)
		for (int i = 0; i < t->n / 2; i++)
			for (int k = 0; k < 2; k++) {
				double x = t->p[i][k];
				t->p[i][k] = t->p[t->n - 1 - i][k];
				t->p[t->n - 1 - i][k] = x;
			}
	return true;
}

// Fraction (u, v) de l'image de la face q au point (x, y) des axes a0, a1 : inverse de la correspondance des coins du VDP1
// (UV_COINS : u de s0 vers s3, v de s0 vers s1), par la méthode de Newton.
static void fraction_image(const DsvQuad *q, int a0, int a1, double x, double y, double *u, double *v) {
	const double A[2] = { q->s[0][a0], q->s[0][a1] }, D[2] = { q->s[1][a0], q->s[1][a1] };
	const double C[2] = { q->s[2][a0], q->s[2][a1] }, B[2] = { q->s[3][a0], q->s[3][a1] };
	double U = 0.5, V = 0.5;
	for (int it = 0; it < 16; it++) {
		double F[2], Ju[2], Jv[2];
		for (int k = 0; k < 2; k++) {
			F[k] = (1 - U) * (1 - V) * A[k] + U * (1 - V) * B[k] + U * V * C[k] + (1 - U) * V * D[k] - (k ? y : x);
			Ju[k] = (1 - V) * (B[k] - A[k]) + V * (C[k] - D[k]);
			Jv[k] = (1 - U) * (D[k] - A[k]) + U * (C[k] - B[k]);
		}
		const double det = Ju[0] * Jv[1] - Ju[1] * Jv[0];
		if (det > -1e-9 && det < 1e-9)
			break;
		U -= (F[0] * Jv[1] - F[1] * Jv[0]) / det;
		V -= (Ju[0] * F[1] - Ju[1] * F[0]) / det;
	}
	*u = U; *v = V;
}

typedef struct { DsvQuad *q; uint32_t *e; int n, cap; } Morceaux;
static bool morceau_ajouter(Morceaux *m, const DsvQuad *q, uint32_t e) {
	if (m->n == m->cap) {
		int c = m->cap ? 2 * m->cap : 256;
		DsvQuad *nq = realloc(m->q, c * sizeof(DsvQuad));
		if (!nq)
			return false;
		m->q = nq;
		uint32_t *ne = realloc(m->e, c * sizeof(uint32_t));
		if (!ne)
			return false;
		m->e = ne; m->cap = c;
	}
	m->q[m->n] = *q;
	m->e[m->n++] = e;
	return true;
}

static int racine_uf(uint16_t *pere, int i) {
	while (pere[i] != i) {
		pere[i] = pere[pere[i]];
		i = pere[i];
	}
	return i;
}
static bool decoupe_exclue(int i) {   // semi-transparente ou « fond » : rang de separer
	const DsvQuad *t = &poses_cour->types[DSV_DECOR_QUAD(poses_cour->entrees[i])];
	return (t->drapeaux & 0x1200) || ((t->drapeaux >> 10) & 3) == 3;
}

// Polygone convexe t (sens direct) rentré de d sur chaque arête ; faux s'il disparaît.
static bool poly_retrait(const Poly *t, double d, Poly *out) {
	if (d <= 0) {
		*out = *t;
		return true;
	}
	double a[DECOUPE_SOMMETS][3];   // droites : nx x + ny y = c, normale vers l'intérieur (gauche)
	for (int i = 0; i < t->n; i++) {
		const double *p = t->p[i], *r = t->p[(i + 1) % t->n];
		const double dx = r[0] - p[0], dy = r[1] - p[1], l = sqrt(dx * dx + dy * dy);
		if (l < 1e-9)
			return false;
		a[i][0] = -dy / l; a[i][1] = dx / l;
		a[i][2] = a[i][0] * p[0] + a[i][1] * p[1] + d;
	}
	out->n = t->n;
	for (int i = 0; i < t->n; i++) {
		const double *u = a[(i + t->n - 1) % t->n], *v = a[i];
		const double det = u[0] * v[1] - u[1] * v[0];
		if (det > -1e-12 && det < 1e-12)
			return false;
		out->p[i][0] = (u[2] * v[1] - u[1] * v[2]) / det;
		out->p[i][1] = (u[0] * v[2] - u[2] * v[0]) / det;
	}
	return aire_poly(out) > DECOUPE_EPS;
}

// Morceau g (polygone des axes a0, a1, dans le plan de f0) de la face f, en quads (éventail) au rang donné : sommets arrondis à
// l'unité du jeu, image de la face à chaque sommet (comme les zones de decouper_groupe).
static bool poly_morceaux(int f, int f0, const Poly *g, int a0, int a1, int dom, int sens, int rang, Morceaux *mo) {
	const int16_t *nn = poses_cour->normales[DSV_DECOR_QUAD(poses_cour->entrees[f0])];
	const uint32_t e = poses_cour->entrees[f];
	const DsvQuad *ty = &poses_cour->types[DSV_DECOR_QUAD(e)];
	const int16_t *po = poses_cour->poses[DSV_DECOR_POSE(e)];
	DsvQuad fm;
	monde(f, &fm);
	const double dd = poses_cour->ds[f0] / 256.0;
	int16_t v[DECOUPE_SOMMETS][3];
	for (int i = 0; i < g->n; i++) {
		const double x = g->p[i][0], y = g->p[i][1];
		const long rx = (long)(x < 0 ? x - 0.5 : x + 0.5), ry = (long)(y < 0 ? y - 0.5 : y + 0.5);
		const double w = (dd * 16384.0 - nn[a0] * (double)rx - nn[a1] * (double)ry) / nn[dom];
		v[i][a0] = (int16_t)rx;
		v[i][a1] = (int16_t)ry;
		v[i][dom] = (int16_t)(w < 0 ? w - 0.5 : w + 0.5);
	}
	for (int s0 = 1; s0 + 1 < g->n; s0 += 2) {
		const int idx[4] = { 0, s0, s0 + 1, s0 + 2 < g->n ? s0 + 2 : s0 + 1 };
		DsvQuad d = *ty;
		if (sens < 0 && !(d.drapeaux & 0x2000))
			d.drapeaux ^= 0x4000;
		for (int c = 0; c < 4; c++) {
			double u, w;
			fraction_image(&fm, a0, a1, v[idx[c]][a0], v[idx[c]][a1], &u, &w);
			for (int k = 0; k < 3; k++)
				d.s[c][k] = (int16_t)(v[idx[c]][k] - po[k]);
			const double fu = u * 4096, fw = w * 4096;
			d.uv[c][0] = (int16_t)(fu < -16384 ? -16384 : fu > 16384 ? 16384 : fu);
			d.uv[c][1] = (int16_t)(fw < -16384 ? -16384 : fw > 16384 ? 16384 : fw);
		}
		if (!morceau_ajouter(mo, &d, DSV_DECOR(0, DSV_DECOR_POSE(e), rang)))
			return false;
	}
	return true;
}

// Découpe au contour : chaque face du groupe (ordre du dessin du jeu) perd la partie que couvre une face peinte après elle,
// opaque (salle_texture_opaque) et vue de la caméra du gameplay (comme decouper, en polygones quelconques du plan). Les faces du
// dessus restent entières ; plus rien ne se superpose dans le groupe. Rangs de separer gardés (faces et morceaux) : les faces
// exclues du groupe (semi-transparentes, « fond ») qui les recouvrent restent ordonnées comme avant.
// Beaucoup moins de morceaux que les zones quand de grandes faces se recouvrent en éventail (cavernes 018 : groupes de 9 à 15
// faces jusqu'à 161 morceaux par face en zones). Une face du dessus non opaque (pixels de couleur 0) ou cachée de la caméra qui
// recouvre encore une face du dessous : groupe refusé, laissé entier (rangs de separer).
static bool decouper_contour(const int *membres, int nm, Morceaux *mo, uint8_t *remplacee) {
	contour_fait = false;
	const int f0 = membres[0];
	const int16_t *nn = poses_cour->normales[DSV_DECOR_QUAD(poses_cour->entrees[f0])];
	int dom = 0;
	for (int k = 1; k < 3; k++)
		if (abs(nn[k]) > abs(nn[dom]))
			dom = k;
	const int a0 = dom == 0 ? 1 : 0, a1 = dom == 2 ? 1 : 2;
	Poly *l = NULL, *l2 = NULL;
	int nl = 0, cl = 0, nl2 = 0, cl2 = 0;
	const int n0 = mo->n;
	bool ok = true;
	for (int m = 0; m < nm && ok; m++) {
		const int f = membres[m];
		Poly t;
		int sens;
		if (!face_poly(f, a0, a1, &t, &sens))
			continue;
		if (cl == 0) { l = malloc(64 * sizeof(Poly)); cl = l ? 64 : 0; ok = l != NULL; }
		if (!ok)
			break;
		nl = 0;
		l[nl++] = t;
		bool touchee = false;
		for (int j = m + 1; j < nm && nl && ok; j++) {
			const int g = membres[j];
			DsvQuad fg;
			monde(g, &fg);
			Poly u0, u;
			int su;
			if (!face_poly(g, a0, a1, &u0, &su))
				continue;
			if (!vue_camera(&fg, dom) || !salle_texture_opaque(contour_fichier, fg.texture)) {
				// face du dessus qui laisse voir dessous (pixels de couleur 0) ou cachée de la caméra : rien à retirer ; si elle
				// recouvre encore f, la superposition reste : groupe laissé entier (rangs de separer, comme avant)
				for (int k = 0; k < nl && ok; k++) {
					Poly x;
					if (!inter_poly(&l[k], &u0, &x))
						ok = false;
					else if (x.n >= 3 && aire_poly(&x) > DECOUPE_EPS)
						ok = false;
				}
				continue;
			}
			if (!poly_retrait(&u0, DECOUPE_CONTOUR_RETRAIT, &u))
				continue;
			nl2 = 0;
			for (int k = 0; k < nl && ok; k++) {
				Poly x;
				if (!inter_poly(&l[k], &u, &x)) { ok = false; break; }
				if (x.n >= 3 && aire_poly(&x) > DECOUPE_EPS) {
					touchee = true;
					ok = moins_poly(&l[k], &u, &l2, &nl2, &cl2);
				} else {
					if (nl2 == cl2) {
						int c = cl2 ? 2 * cl2 : 64;
						Poly *n = realloc(l2, c * sizeof(Poly));
						if (!n) { ok = false; break; }
						l2 = n; cl2 = c;
					}
					l2[nl2++] = l[k];
				}
			}
			if (ok) {
				Poly *s = l; l = l2; l2 = s;
				int c = cl; cl = cl2; cl2 = c;
				nl = nl2;
			}
		}
		if (!ok || !touchee)
			continue;
		for (int k = 0; k < nl && ok; k++)   // rang de separer de la face : elle peut recouvrir une face exclue du groupe
			ok = poly_morceaux(f, f0, &l[k], a0, a1, dom, sens, (int)DSV_DECOR_RANG(poses_cour->entrees[f]), mo);
		if (ok)
			remplacee[f] = 1;   // ses morceaux, ou rien si elle est entièrement couverte
	}
	if (ok && mo->n - n0 > DECOUPE_CONTOUR_RATIO * nm)
		ok = false;
	if (!ok) {
		mo->n = n0;
		for (int m = 0; m < nm; m++)
			remplacee[membres[m]] = 0;
	} else {
		salle_ram_groupes_contour++;
		contour_fait = true;
	}
	free(l); free(l2);
	return ok;
}

// Groupe membres[0..nm) (ordre du dessin du jeu) : zones, puis morceaux de chaque face couverte par une autre (remplacee[f] = 1).
// Faux : groupe laissé entier (place, sommets, pile).
static bool decouper_groupe(const int *membres, int nm, Morceaux *mo, uint8_t *remplacee) {
	contour_fait = false;
#if DECOUPE_CONTOUR == 2
	return decouper_contour(membres, nm, mo, remplacee);
#endif
	const int f0 = membres[0];
	const int16_t *nn = poses_cour->normales[DSV_DECOR_QUAD(poses_cour->entrees[f0])];
	int dom = 0;
	for (int k = 1; k < 3; k++)
		if (abs(nn[k]) > abs(nn[dom]))
			dom = k;
	const int a0 = dom == 0 ? 1 : 0, a1 = dom == 2 ? 1 : 2;
	Zone *z = NULL, *z2 = NULL;
	int nz = 0, cz = 0, nz2 = 0, cz2 = 0;
	Poly *lib = NULL, *lib2 = NULL, *rest = NULL;
	int nl = 0, cl = 0, nl2 = 0, cl2 = 0, nr = 0, cr = 0;
	bool ok = true;
	for (int m = 0; m < nm && ok; m++) {
		const int f = membres[m];
		Poly t;
		int sens;
		if (!face_poly(f, a0, a1, &t, &sens))
			continue;                                    // face plate dans ce plan : gardée entière
		nz2 = 0;
		nl = 0;
		if (cl == 0) { lib = malloc(64 * sizeof(Poly)); cl = lib ? 64 : 0; ok = lib != NULL; }
		if (ok) lib[nl++] = t;
		for (int r = 0; r < nz && ok; r++) {
			Poly x;
			if (!inter_poly(&z[r].g, &t, &x)) { ok = false; break; }
			if (x.n >= 3 && aire_poly(&x) > DECOUPE_EPS) {
				uint16_t pile[DECOUPE_PILE + 1];
				memcpy(pile, z[r].pile, z[r].nf * sizeof(uint16_t));
				pile[z[r].nf] = (uint16_t)f;
				ok = zone_ajouter(&z2, &nz2, &cz2, &x, pile, z[r].nf + 1);
				nr = 0;
				ok = ok && moins_poly(&z[r].g, &t, &rest, &nr, &cr);
				for (int k = 0; k < nr && ok; k++)
					ok = zone_ajouter(&z2, &nz2, &cz2, &rest[k], z[r].pile, z[r].nf);
				// partie libre de f : moins cette zone
				nl2 = 0;
				for (int k = 0; k < nl && ok; k++)
					ok = moins_poly(&lib[k], &z[r].g, &lib2, &nl2, &cl2);
				if (ok) {
					Poly *s = lib; lib = lib2; lib2 = s;
					int c = cl; cl = cl2; cl2 = c;
					nl = nl2;
				}
			} else
				ok = zone_ajouter(&z2, &nz2, &cz2, &z[r].g, z[r].pile, z[r].nf);
		}
		const uint16_t seul = (uint16_t)f;
		for (int k = 0; k < nl && ok; k++)
			ok = zone_ajouter(&z2, &nz2, &cz2, &lib[k], &seul, 1);
		Zone *s = z; z = z2; z2 = s;
		int c = cz; cz = cz2; cz2 = c;
		nz = nz2;
	}
	// morceaux : faces d'au moins une zone à plusieurs faces
	const int n0 = mo->n;
	for (int m = 0; m < nm && ok; m++) {
		const int f = membres[m];
		bool couverte = false;
		for (int r = 0; r < nz && !couverte; r++)
			for (int k = 0; k < z[r].nf; k++)
				if (z[r].pile[k] == f && z[r].nf > 1)
					couverte = true;
		if (!couverte)
			continue;
		const uint32_t e = poses_cour->entrees[f];
		const DsvQuad *ty = &poses_cour->types[DSV_DECOR_QUAD(e)];
		const int16_t *po = poses_cour->poses[DSV_DECOR_POSE(e)];
		DsvQuad fm;
		monde(f, &fm);
		Poly t;
		int sens = 1;
		face_poly(f, a0, a1, &t, &sens);
		const double dd = poses_cour->ds[f0] / 256.0;
		for (int r = 0; r < nz && ok; r++) {
			int rang = -1;
			for (int k = 0; k < z[r].nf; k++)
				if (z[r].pile[k] == f)
					rang = k;
			if (rang < 0)
				continue;
			const Poly *g = &z[r].g;
			int16_t v[DECOUPE_SOMMETS][3];
			for (int i = 0; i < g->n; i++) {
				const double x = g->p[i][0], y = g->p[i][1];
				const long rx = (long)(x < 0 ? x - 0.5 : x + 0.5), ry = (long)(y < 0 ? y - 0.5 : y + 0.5);
				const double w = (dd * 16384.0 - nn[a0] * (double)rx - nn[a1] * (double)ry) / nn[dom];
				v[i][a0] = (int16_t)rx;
				v[i][a1] = (int16_t)ry;
				v[i][dom] = (int16_t)(w < 0 ? w - 0.5 : w + 0.5);
			}
			for (int s0 = 1; s0 + 1 < g->n && ok; s0 += 2) {   // éventail de quads : (0, s, s+1, s+2), le dernier peut être un triangle
				const int idx[4] = { 0, s0, s0 + 1, s0 + 2 < g->n ? s0 + 2 : s0 + 1 };
				DsvQuad d = *ty;
				if (sens < 0 && !(d.drapeaux & 0x2000))
					d.drapeaux ^= 0x4000;                    // sommets dans l'autre sens : test de face arrière inversé
				for (int c = 0; c < 4; c++) {
					double u, w;
					fraction_image(&fm, a0, a1, v[idx[c]][a0], v[idx[c]][a1], &u, &w);
					for (int k = 0; k < 3; k++)
						d.s[c][k] = (int16_t)(v[idx[c]][k] - po[k]);
					const double fu = u * 4096, fw = w * 4096;
					d.uv[c][0] = (int16_t)(fu < -16384 ? -16384 : fu > 16384 ? 16384 : fu);
					d.uv[c][1] = (int16_t)(fw < -16384 ? -16384 : fw > 16384 ? 16384 : fw);
				}
				ok = morceau_ajouter(mo, &d, DSV_DECOR(0, DSV_DECOR_POSE(e), rang));
			}
		}
		if (ok)
			remplacee[f] = 1;
	}
	if (ok && mo->n - n0 > DECOUPE_RATIO * nm)       // trop de morceaux pour le moteur 3D : groupe laissé entier
		ok = false;
	if (!ok) {                                       // groupe laissé entier
		mo->n = n0;
		for (int m = 0; m < nm; m++)
			remplacee[membres[m]] = 0;
	}
	free(z); free(z2); free(lib); free(lib2); free(rest);
#if DECOUPE_CONTOUR >= 1
	if (!ok)                                         // zones refusées : découpe au contour (decouper_contour)
		return decouper_contour(membres, nm, mo, remplacee);
#endif
	return ok;
}
#endif

// --- 3. Quads DS ----------------------------------------------------------------------------------

#define ELARGIR 0     // plus d'élargissement depuis (toit 010_00 : biseau prolongé au-dessus du toit ; 256 = 1 unité avant)
static const uint8_t UV_COINS[4][2] = { { 0, 0 }, { 0, 1 }, { 1, 1 }, { 1, 0 } };   // s0..s3 -> coins A, D, C, B du VDP1

static void taille_texture(int t, int *w, int *h) {
	uint32_t c = H16(DESCRIPTEURS + 4 * t + 2);
	// comme 0x060191B8 (CMDSIZE de la commande VDP1) : largeur / 8 - 1 en bits 6-9, hauteur / 2 - 1 en bits 0-5
	*w = (((c >> 6) & 15) + 1) * 8;
	*h = ((c & 63) + 1) * 2;
}

// q : face brute ; p : ses sommets x 256 (décalés par separer) ; texture : index dans la salle ; partie : face raccourcie
// (raccourcir), q->uv = fraction de l'image à chaque coin (x 4096).
static void quad_ds(DsvQuad *q, const int32_t p[4][3], int echelle, bool elargi, u16 texture, bool partie) {
	int w, h;
	taille_texture(q->texture, &w, &h);
	int32_t uv[4][2], dp[4][3] = { { 0 } }, duv[4][2] = { { 0 } };
	for (int c = 0; c < 4; c++) {
		uv[c][0] = partie ? q->uv[c][0] * w / 16 : UV_COINS[c][0] * w * 256;   // x 4096 -> x 256
		uv[c][1] = partie ? q->uv[c][1] * h / 16 : UV_COINS[c][1] * h * 256;
	}
	// élargissement : chaque sommet poussé de ELARGIR le long de ses deux arêtes, texture prolongée d'autant (le VDP1
	// dessine les bords des deux quads voisins, la DS un seul : fentes d'un pixel aux jonctions en T du décor)
	for (int a = 0; elargi && ELARGIR && a < 4; a++) {   // inv ci-dessous suppose ELARGIR = 256
		int b = (a + 1) & 3;
		int64_t d[3], l2 = 0;
		for (int k = 0; k < 3; k++) {
			d[k] = p[a][k] - p[b][k];
			l2 += d[k] * d[k];
		}
		uint32_t l = racine64((uint64_t)l2);         // x 256
		if (l < 1)
			continue;
		int32_t inv = division(1 << 28, (int32_t)l);  // 2^20 x ELARGIR / l
		for (int k = 0; k < 3; k++) {
			int32_t e = (int32_t)((d[k] * inv) >> 20);
			dp[a][k] += e;
			dp[b][k] -= e;
		}
		for (int k = 0; k < 2; k++) {
			int32_t e = (int32_t)(((int64_t)(uv[a][k] - uv[b][k]) * inv) >> 20);
			duv[a][k] += e;
			duv[b][k] -= e;
		}
	}
	u16 attr = q->drapeaux;
	q->texture = texture;
	q->drapeaux = (attr & 0x2000 ? QUAD_DOUBLE : 0) | (attr & 0x4000 ? QUAD_INVERSE : 0) | (((attr >> 10) & 3) << 2)
		| (attr & 0x1200 ? QUAD_TRANSP : 0) | (attr & 0x0200 ? QUAD_MESH : 0) | ((attr & 3) << 6);
	for (int c = 0; c < 4; c++) {
		for (int k = 0; k < 3; k++)                  // x et z échangés
			q->s[c][2 - k] = (int16_t)arrondi((int64_t)(p[c][k] + dp[c][k]) << echelle, 8);
		for (int k = 0; k < 2; k++)
			q->uv[c][k] = (int16_t)arrondi((int64_t)(uv[c][k] + duv[c][k]) * 16, 8);
	}
}

#ifdef ZONE_HORS_DS
// --- Coins ouverts cousus -------------------------------------------------------------------------------------------------
// Données du jeu (JLO Base 013_03_p1, sol en pente) : deux faces vues A et B ont un sommet commun c0 ; l'arête (c0, c1) de A et l'arête
// (c0, x) de B ne sont partagées par aucune autre face, x à moins de COUTURE_COIN unités de c1 : le triangle (c0, c1, x) n'est
// couvert par rien (son centre sur aucune face vue, à une demi-unité près). Un triangle est ajouté : quad (c0, c1, x, x) aux
// sommets exacts des deux faces, même pose que A (même calcul de sommets au dessin : ses côtés tombent sur les pixels des
// arêtes voisines), texture, niveau et mode de A, face double ; x prend les uv de c1. Faces vues : décor hors transparentes et
// « fond », sommets quad + pose (dessin de rendu.c, rang à part). Relevé outils/diagnostic/fentes (toutes les salles).
#define COUTURE_COIN 4.5   // unités du jeu
typedef struct { int32_t v[4][3]; int entree; } FaceCouture;
static bool cc_egal(const int32_t *a, const int32_t *b) { return a[0] == b[0] && a[1] == b[1] && a[2] == b[2]; }
static double cc_d2(const int32_t *a, const int32_t *b) {
	double s = 0;
	for (int k = 0; k < 3; k++) s += (double)(a[k] - b[k]) * (a[k] - b[k]);
	return s;
}
static int cc_arete(const FaceCouture *F, int n, int sauf, const int32_t *p, const int32_t *r) {   // une autre face a (p, r)
	for (int j = 0; j < n; j++) {
		if (j == sauf)
			continue;
		for (int l = 0; l < 4; l++) {
			const int32_t *u = F[j].v[l], *w = F[j].v[(l + 1) & 3];
			if ((cc_egal(u, p) && cc_egal(w, r)) || (cc_egal(u, r) && cc_egal(w, p)))
				return 1;
		}
	}
	return 0;
}
static bool cc_sur_face(const FaceCouture *f, const double g[3], double tol) {   // g dans un des triangles 0-1-2 / 0-2-3
	static const int T[2][3] = { { 0, 1, 2 }, { 0, 2, 3 } };
	for (int t = 0; t < 2; t++) {
		const int32_t *a = f->v[T[t][0]], *b = f->v[T[t][1]], *c = f->v[T[t][2]];
		double u[3], v[3], w[3], n[3];
		for (int k = 0; k < 3; k++) { u[k] = b[k] - a[k]; v[k] = c[k] - a[k]; w[k] = g[k] - a[k]; }
		n[0] = u[1] * v[2] - u[2] * v[1]; n[1] = u[2] * v[0] - u[0] * v[2]; n[2] = u[0] * v[1] - u[1] * v[0];
		const double nn = n[0] * n[0] + n[1] * n[1] + n[2] * n[2];
		if (nn <= 0)
			continue;
		if (fabs((n[0] * w[0] + n[1] * w[1] + n[2] * w[2]) / sqrt(nn)) > tol)
			continue;
		const double uu = u[0] * u[0] + u[1] * u[1] + u[2] * u[2], uv = u[0] * v[0] + u[1] * v[1] + u[2] * v[2];
		const double vv = v[0] * v[0] + v[1] * v[1] + v[2] * v[2];
		const double wu = w[0] * u[0] + w[1] * u[1] + w[2] * u[2], wv = w[0] * v[0] + w[1] * v[1] + w[2] * v[2];
		const double den = uu * vv - uv * uv;
		if (den <= 0)
			continue;
		const double l1 = (vv * wu - uv * wv) / den, l2 = (uu * wv - uv * wu) / den;
		if (l1 >= -1e-6 && l2 >= -1e-6 && l1 + l2 <= 1 + 1e-6)
			return true;
	}
	return false;
}
// Renvoie le nombre de triangles, quads dans *sq et entrées (n° de quad à ajouter) dans *se (malloc, à libérer).
static int coins_coudre(const DsvQuad *q, const uint32_t *dec, int nd, const int16_t (*pos)[3], int ech,
                        DsvQuad **sq, uint32_t **se) {
	*sq = NULL; *se = NULL;
	FaceCouture *F = malloc((nd ? nd : 1) * sizeof *F);
	int n = 0, nc = 0, cap = 0;
	if (!F)
		return 0;
	for (int i = 0; i < nd; i++) {
		const DsvQuad *f = &q[DSV_DECOR_QUAD(dec[i])];
		if ((f->drapeaux & QUAD_TRANSP) || ((f->drapeaux >> 2) & 3) == 3)
			continue;
		const int16_t *p = pos[DSV_DECOR_POSE(dec[i])];
		for (int c = 0; c < 4; c++)
			for (int k = 0; k < 3; k++)
				F[n].v[c][k] = f->s[c][k] + p[k];
		bool double_ = false;   // même face posée deux fois (D.Castle 107_00_p4) : une seule, sinon ses arêtes paraissent partagées
		for (int j = 0; j < n && !double_; j++) {
			int communs = 0;
			for (int c = 0; c < 4; c++)
				for (int d = 0; d < 4; d++)
					if (cc_egal(F[n].v[c], F[j].v[d])) { communs++; break; }
			double_ = communs == 4;
		}
		if (!double_)
			F[n++].entree = i;
	}
	const double tol2 = COUTURE_COIN * COUTURE_COIN * (double)(1 << ech) * (1 << ech), dans = 0.5 * (1 << ech);
	for (int i = 0; i < n; i++)
		for (int k = 0; k < 4; k++) {
			const int32_t *a = F[i].v[k], *b = F[i].v[(k + 1) & 3];
			if (cc_egal(a, b) || cc_arete(F, n, i, a, b))
				continue;   // arête nulle ou partagée
			if (cc_d2(a, b) <= tol2)
				continue;   // arête courte : tout y serait « proche »
			for (int j = 0; j < n; j++) {
				if (j == i)
					continue;
				for (int l = 0; l < 4; l++) {
					const int32_t *u = F[j].v[l], *w = F[j].v[(l + 1) & 3];
					// bm, am : bouts de l'arête de B en face de b et de a
					const int32_t *am = cc_d2(a, u) <= cc_d2(a, w) ? u : w, *bm = am == u ? w : u;
					if (cc_egal(u, w) || cc_d2(a, am) > tol2 || cc_d2(b, bm) > tol2 || cc_egal(a, bm) || cc_egal(b, am))
						continue;
					const bool coin_a = cc_egal(a, am), coin_b = cc_egal(b, bm);
					if (coin_a == coin_b)
						continue;   // même arête, ou aucun bout commun (fentes parallèles comblées : plus de trous en 013_03)
					// arête de B ouverte ou non (S.Castle 082_04_p2 : celle de B est aussi celle du sol) ; une fois si les deux le sont
					if (j < i && !cc_arete(F, n, j, u, w))
						continue;
					double g[3];
					bool couvert = false;
					for (int c = 0; c < 3; c++) g[c] = (a[c] + b[c] + (coin_a ? bm[c] : am[c])) / 3.0;   // centre du triangle
					for (int j2 = 0; j2 < n && !couvert; j2++)
						couvert = cc_sur_face(&F[j2], g, dans);
					if (couvert)
						continue;
					if (nc == cap) {
						cap = cap ? 2 * cap : 64;
						DsvQuad *nq = realloc(*sq, cap * sizeof **sq);
						uint32_t *ne = realloc(*se, cap * sizeof **se);
						if (nq) *sq = nq;
						if (ne) *se = ne;
						if (!nq || !ne)
							goto fin;
					}
					const uint32_t en = dec[F[i].entree];
					const DsvQuad *m = &q[DSV_DECOR_QUAD(en)];
					const int16_t *p = pos[DSV_DECOR_POSE(en)];
					DsvQuad *t = &(*sq)[nc];
					t->texture = m->texture;
					t->drapeaux = (uint16_t)((m->drapeaux & ~(QUAD_INVERSE | QUAD_TRANSP | QUAD_MESH)) | QUAD_DOUBLE);
					// triangle (c0, c1, x, x) : c0 bout commun, c1 l'autre bout de A, x celui de B
					const int ka = k, kb = (k + 1) & 3;
					const int32_t *v[4] = { a, b, bm, bm };
					int uvc[4] = { ka, kb, kb, kb };
					if (coin_b) {
						v[0] = b; v[1] = a; v[2] = v[3] = am;
						uvc[0] = kb; uvc[1] = uvc[2] = uvc[3] = ka;
					}
					for (int c = 0; c < 4; c++) {
						for (int kk = 0; kk < 3; kk++)
							t->s[c][kk] = (int16_t)(v[c][kk] - p[kk]);
						t->uv[c][0] = m->uv[uvc[c]][0];
						t->uv[c][1] = m->uv[uvc[c]][1];
					}
					bool vu = false;   // même couture par une autre face B de la même arête (sol et mur)
					for (int c = 0; c < nc && !vu; c++)
						vu = (*se)[c] == DSV_DECOR(0, DSV_DECOR_POSE(en), 0) && !memcmp((*sq)[c].s, t->s, sizeof t->s);
					if (!vu)
						(*se)[nc++] = DSV_DECOR(0, DSV_DECOR_POSE(en), 0);
				}
			}
		}
fin:
	free(F);
	return nc;
}
#endif

// --- 4. Salle complète ----------------------------------------------------------------------------

static uint32_t aligner(uint32_t x) { return (x + 3) & ~3u; }
static void quads_inverser(DsvQuad *q, int n) {
	for (int i = 0, j = n - 1; i < j; i++, j--) {
		const DsvQuad t = q[i];
		q[i] = q[j];
		q[j] = t;
	}
}

// --- 4. Décor rangé par voisinage pour l'élimination par blocs (rendu.c ; piste R1) ---------------
// rendu.c teste les quads du décor par blocs de 32 consécutifs (BoxTest) : dans l'ordre des objets du jeu, un bloc couvre en
// médiane 27 % du sol de la salle (011_00, mesuré sur l'export), et presque tous restent visibles. Ici le décor est trié par
// position (code de Morton du centre, 7 bits par axe), puis chaque bloc de 32 par texture (moins de changements de texture).
// Les faces « fond » (tri 3, dessinées dans l'ordre de la liste par dessiner_fond) restent à la fin, dans leur ordre. Le dessin
// ne dépend pas de l'ordre des faces opaques (tampon de profondeur ; faces superposées déjà avancées par separer) ni des
// transparentes (triées par profondeur au dessin). Travail : nd mots après les données de la salle ; sans place, ordre gardé.
#define BLOC_DECOR 32   // = BLOC de rendu.c
// Les entrées du décor sont rangées (les quads des types ne bougent pas) en blocs de BLOC_DECOR serrés : découpe récursive de
// la liste sur l'axe le plus long de la boîte des centres, à la médiane, la partie gauche gardant un multiple de BLOC_DECOR
// (chaque feuille = un bloc du BoxTest de rendu.c) ; faces « fond » à la fin, dans l'ordre de la liste ; puis par texture dans
// chaque bloc. Centre = celui de la face posée (salle_decor_quad). Compte hors DS (outils/diagnostic/rejets_saturn/compter.sh,
// 70 captures) : blocs plus serrés que l'ordre de Morton, décor estimé -19 % (docs/performance.md §2).
static const DsvQuad *rg_q;
static const int16_t (*rg_poses)[3], (*rg_rangs)[3];
static const uint32_t *rg_dec;
static int rg_axe;
static int32_t centre_entree(uint32_t i, int axe) {
	DsvQuad f;
	salle_decor_quad(rg_q, rg_poses, rg_rangs, rg_dec[i], &f);
	return f.s[0][axe] + f.s[1][axe] + f.s[2][axe] + f.s[3][axe];
}
static int par_centre(const void *a, const void *b) {
	uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
	int32_t cx = centre_entree(x, rg_axe), cy = centre_entree(y, rg_axe);
	return cx != cy ? (cx > cy) - (cx < cy) : (x > y) - (x < y);   // à égalité : ordre de la liste (résultat stable)
}
static void couper_blocs(uint32_t *ix, int n) {
	while (n > BLOC_DECOR) {
		int32_t mn[3] = {INT32_MAX, INT32_MAX, INT32_MAX}, mx[3] = {INT32_MIN, INT32_MIN, INT32_MIN};
		for (int i = 0; i < n; i++)
			for (int k = 0; k < 3; k++) {
				int32_t c = centre_entree(ix[i], k);
				if (c < mn[k]) mn[k] = c;
				if (c > mx[k]) mx[k] = c;
			}
		rg_axe = 0;
		for (int k = 1; k < 3; k++)
			if ((int64_t)mx[k] - mn[k] > (int64_t)mx[rg_axe] - mn[rg_axe])
				rg_axe = k;
		qsort(ix, n, sizeof(uint32_t), par_centre);
		const int g = ((n / BLOC_DECOR + 1) / 2) * BLOC_DECOR;   // 0 < g < n pour n > BLOC_DECOR
		couper_blocs(ix, g);
		ix += g;
		n -= g;
	}
}
static int par_cle(const void *a, const void *b) {
	uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
	return (x > y) - (x < y);
}
static void ranger_decor(uint32_t *dec, int nd, uint32_t *cle, const DsvQuad *q, const int16_t (*poses)[3],
                         const int16_t (*rangs)[3]) {
	if (nd < 2 || nd > 0x1FFF)
		return;
	const uint32_t masque = 0x1FFF;   // n° d'entrée dans la clé de texture
	rg_q = q; rg_poses = poses; rg_rangs = rangs; rg_dec = dec;
	DsvQuad f;
	int nf = 0;   // faces hors « fond » d'abord, puis les « fond » dans leur ordre
	for (int i = 0; i < nd; i++) {
		salle_decor_quad(q, poses, rangs, dec[i], &f);
		if (((f.drapeaux >> 2) & 3) != 3)
			cle[nf++] = (uint32_t)i;
	}
	for (int i = 0, k = nf; i < nd; i++) {
		salle_decor_quad(q, poses, rangs, dec[i], &f);
		if (((f.drapeaux >> 2) & 3) == 3)
			cle[k++] = (uint32_t)i;
	}
	couper_blocs(cle, nf);
	for (int b = 0; b < nf; b += BLOC_DECOR) {   // dans chaque bloc : par texture
		int n = nf - b < BLOC_DECOR ? nf - b : BLOC_DECOR;
		for (int j = b; j < b + n; j++)
			cle[j] = (uint32_t)q[DSV_DECOR_QUAD(dec[cle[j] & masque])].texture << 13 | (cle[j] & masque);
		qsort(cle + b, n, sizeof(uint32_t), par_cle);
	}
	// permutation sur place : la place j reçoit l'entrée cle[j] ; bit 31 = place faite
	for (int j = 0; j < nd; j++)
		cle[j] &= masque;
	for (int j = 0; j < nd; j++) {
		if (cle[j] & 0x80000000u)
			continue;
		uint32_t t = dec[j];
		int k = j;
		for (;;) {
			int s = (int)(cle[k] & masque);
			cle[k] |= 0x80000000u;
			if (s == j) {
				dec[k] = t;
				break;
			}
			dec[k] = dec[s];
			k = s;
		}
	}
	rg_dec = NULL;
}

// Décalage de separer (rang x 1,5 unité le long de VERS_CAMERA, x 256), arrondi à l'échelle, x et z échangés comme quad_ds.
void salle_rangs(int echelle, s16 rangs[DSV_DECOR_RANGS][3]) {
	for (int r = 0; r < DSV_DECOR_RANGS; r++)
		for (int k = 0; k < 3; k++)
			rangs[r][2 - k] = (s16)arrondi((int64_t)(r * 384 * VERS_CAMERA[k] / 4096) << echelle, 8);
}

// Faces posées de la salle n de la carte en RAM (ordre de construction d'un groupe, salle.c).
int salle_ram_faces(int salle) {
	uint32_t A = H32(TABLE_A), C = H32(TABLE_C);
	Maillages m;
	int nd = 0;
	for (uint32_t p = A + 2 * H16(A + 6 * salle); maillages_objet(p, C, &m); p += 8)
		nd += faces(&m, NULL, NULL, NULL);
	return nd;
}

int salle_ram_decoupees;   // faces du décor supprimées ou raccourcies par la dernière construction (decouper)
int salle_ram_pic;   // octets du tampon utilisés au plus haut de la dernière construction (diagnostic, harnais hors DS)

int salle_ram_construire(uint8_t *b, uint32_t max, int carte, int salle, uint32_t *taille) {
	uint32_t A = H32(TABLE_A), C = H32(TABLE_C), B = H32(TABLE_B);
	Maillages m;
	int nb_types = H16(C) / 8;
	max &= ~3u;

	// travail en fin de tampon : 1re face de chaque type du décor dans la table des quads (0xFFFF : type pas posé ; bit 15 :
	// faces déjà écrites)
	uint32_t t_base = aligner(2 * (uint32_t)nb_types);
	if (t_base + sizeof(DsvEnTete) > max)
		return SALLE_MEMOIRE;
	uint16_t *base = (uint16_t *)(b + max - t_base);
	memset(base, 0xFF, 2 * nb_types);

	// comptes : poses (objets du décor), faces posées, faces des types posés ; acteurs, types à modèle (triés), faces des modèles
	uint32_t pd = A + 2 * H16(A + 6 * salle);           // objets du décor (0x06017894)
	int nd = 0, np = 0, ntd = 0;
	for (uint32_t p = pd; maillages_objet(p, C, &m); p += 8, np++) {
		int t = H16(p + 6) & 0x7FFF, k = faces(&m, NULL, NULL, NULL);
		if (t >= nb_types)
			return SALLE_FORMAT;
		nd += k;
		if (base[t] == 0xFFFF) {
			base[t] = ntd;
			ntd += k;
		}
	}
	if (ntd > (int)DSV_DECOR_QUAD(0xFFFFFFFFu) + 1 || np > (int)DSV_DECOR_POSE(0xFFFFFFFFu) + 1 || nd > 0xFFFF)
		return SALLE_FORMAT;
	uint32_t pa = A + 2 * H16(A + 6 * salle + 2);
	int na = 0;
	static uint8_t avec_modele[(0x10000 / 8) / 8];   // un bit par type (au plus 0x10000 / 16 octets de table)
	memset(avec_modele, 0, sizeof(avec_modele));
	for (uint32_t p = pa; H16(p) != 0xFFFF; p += 12) {
		int t = H16(p);
		na++;
		if (acteur_modele(C, p))
			avec_modele[t >> 3] |= 1 << (t & 7);
	}
	int nm = 0, nt_mod = 0;
	for (int t = 0; t < nb_types; t++)
		if (avec_modele[t >> 3] & (1 << (t & 7))) {
			maillages_type(C, t, &m);
			nm += faces(&m, NULL, NULL, NULL);
			nt_mod++;
		}
	int nq = ntd + nm;

	// place : en-tête, quads (types posés, puis modèles), modèles, acteurs, sommets directs, entrées et poses du décor,
	// n° de textures, textures, palettes. Travail de separer en fin de tampon : cle (4 o), d (4 o), rang (2 o) et 2 mots par face
	// posée, normale (6 o) par face de type.
	DsvEnTete *et = (DsvEnTete *)b;
	uint32_t off_quads = sizeof(DsvEnTete), off_mod = off_quads + sizeof(DsvQuad) * nq;
	uint32_t off_act = off_mod + sizeof(DsvModele) * nt_mod, off_sd = off_act + sizeof(DsvActeur) * na;
	uint32_t off_dec = aligner(off_sd + 4 * nm), off_pos = off_dec + 4 * nd;
	uint32_t off_num = aligner(off_pos + 6 * np);
	uint32_t t_sep = 8 * nd + aligner(2 * nd) + aligner(taille_separer(nd)) + aligner(6 * ntd);   // cles, ds, rangs, travail, normales
	uint32_t t_tmp = t_sep > t_base ? t_sep : t_base;   // base ne sert plus quand separer commence
	if (nq > 0xFFFF || (uint64_t)off_num + t_tmp > max)
		return SALLE_MEMOIRE;
	salle_ram_pic = off_num + t_tmp;
	DsvQuad *q = (DsvQuad *)(b + off_quads);
	uint32_t *dec = (uint32_t *)(b + off_dec);
	int16_t (*pos)[3] = (int16_t (*)[3])(b + off_pos);

	// décor : faces de chaque type posé une fois, en coordonnées du type (position 0) ; une entrée par face posée, dans l'ordre
	// de la liste VDP1 du jeu : maillage 1 de tous les objets, puis maillage 2 de tous les objets, objets et faces dans leur
	// ordre [vérifié : dump ENTREE 042_12, ordre_vdp1.py]. Cet ordre décide des faces « fond » (dessiner_fond, la dernière
	// dessus) et des égalités de separer ; rangées objet par objet, le sol de 042_12 (objet 10, maillage 1) passait sur le mur
	// (objet 9, maillage 2). Mêmes entrées, même nombre (nd).
	int n = 0;
	for (int mm = 0; mm < 2; mm++) {
		np = 0;
		for (uint32_t p = pd; maillages_objet(p, C, &m); p += 8, np++) {
			int t = H16(p + 6) & 0x7FFF;
			if (!mm)
				for (int k = 0; k < 3; k++)
					pos[np][k] = (int16_t)m.p[k];
			m.p[0] = m.p[1] = m.p[2] = 0;
			int n1 = 0, k = faces(&m, NULL, NULL, &n1), d = base[t] & 0x7FFF;
			if (!(base[t] & 0x8000)) {
				faces(&m, q + d, NULL, NULL);
				for (int i = d; i < d + k; i++)
					q[i].uv[0][1] = 0;                       // pas direct : élargi (décor)
				base[t] |= 0x8000;
			}
			for (int i = mm ? n1 : 0; i < (mm ? k : n1); i++)
				dec[n++] = DSV_DECOR(d + i, np, 0);
		}
	}
	// modèles des types des acteurs (faces locales, les deux maillages), sommets directs
	DsvModele *mod = (DsvModele *)(b + off_mod);
	uint8_t *sd = b + off_sd;
	int k_mod = 0;
	n = ntd;
	for (int t = 0; t < nb_types; t++)
		if (avec_modele[t >> 3] & (1 << (t & 7))) {
			maillages_type(C, t, &m);
			bool direct = sommets_directs(m.v);
			int k = faces(&m, q + n, direct ? sd + 4 * (n - ntd) : NULL, NULL);
			if (!direct)
				memset(sd + 4 * (n - ntd), 0xFF, 4 * k);
			for (int i = n; i < n + k; i++) {
				q[i].uv[0][1] = direct;                  // modèle direct : pas élargi (la DS remplace ses sommets par ceux de la RAM)
				q[i].uv[0][0] = 0;                       // rang contre le décor (separer_acteurs)
			}
			mod[k_mod].debut = n;
			mod[k_mod++].nombre = k;
			n += k;
		}

	// faces superposées séparées (travail en fin de tampon, sur base qui ne sert plus), rang gardé dans l'entrée ; échelle
	uint8_t *t0 = b + max - t_sep;
	int32_t *cles = (int32_t *)t0, *ds = cles + nd;
	uint16_t *rangs = (uint16_t *)(t0 + 8 * nd);
	uint16_t *travail = (uint16_t *)(t0 + 8 * nd + aligner(2 * nd));
	int16_t (*normales)[3] = (int16_t (*)[3])((uint8_t *)travail + aligner(taille_separer(nd)));
	for (int i = 0; i < ntd; i++) {                  // normale d'une face de type = celle de chacune de ses poses
		Plan p;
		plan(&q[i], &p);
		for (int k = 0; k < 3; k++)
			normales[i][k] = p.n[k];
	}
	Poses ps = { q, dec, (const int16_t (*)[3])pos, cles, rangs, ds, (const int16_t (*)[3])normales };
	poses_cour = &ps;
	const int m_sep = separer(nd, travail);
	separer_acteurs(q, ntd, pa, avec_modele, mod, travail, m_sep);
	for (int k = 0; k < k_mod; k++) {
		mod[k].dessus = 0;
		for (int i = mod[k].debut; i < mod[k].debut + mod[k].nombre; i++)
			mod[k].dessus |= q[i].uv[0][0];   // contre le décor (separer_acteurs)
	}
	int32_t mx = 0;
	for (int i = 0; i < nd; i++) {
		int rang = rangs[i];
		if (rang >= DSV_DECOR_RANGS)
			return SALLE_FORMAT;
		DsvQuad f;
		monde(i, &f);
		for (int c = 0; c < 4; c++)
			for (int k = 0; k < 3; k++) {
				int32_t x = abs(f.s[c][k] * 256 + rang * 384 * VERS_CAMERA[k] / 4096);
				if (x > mx)
					mx = x;
			}
		dec[i] |= DSV_DECOR(0, 0, rang);
	}
	// faces cachées découpées (voir decouper), sans place de plus : etat dans rangs (lus plus haut), n° du quad raccourci dans la
	// 2e moitié du travail de separer (dessin, lu par separer seulement) ; entrées changées après le 2e passage (les faces qui
	// recouvrent sont lues telles quelles). Quads raccourcis après ceux des modèles (ce qui suit les quads décalé d'autant) ;
	// faces couvertes retirées des entrées. Sans place pour les quads : seules les faces couvertes partent.
	const int nq0 = nq, nd_avant = nd;
	// faces superposées découpées au même contour (decouper_groupe) : groupes de faces d'un même plan qui se recouvrent
	// (superposees, union des paires), chacun pris dans l'ordre du dessin du jeu (dessin de separer, 2e moitié du travail) ;
	// morceaux après les quads des modèles, faces remplacées retirées des entrées. Fait : decouper (rectangles) n'a plus lieu.
	bool faite = false;
#ifdef ZONE_HORS_DS
	salle_ram_morceaux = salle_ram_groupes_entiers = salle_ram_groupes_contour = 0;
	contour_fichier = carte + 8;
	{
		uint16_t *pere = rangs;                      // rangs déjà dans les entrées
		for (int i = 0; i < nd; i++)
			pere[i] = (uint16_t)i;
		for (int a = 0; a < m_sep; a++) {
			const int i = travail[a];
			if (decoupe_exclue(i))
				continue;
			const DsvQuad *qi = &q[DSV_DECOR_QUAD(dec[i])];
			int16_t bi[6];
			for (int k = 0; k < 3; k++) {
				bi[k] = mini(qi, k);
				bi[3 + k] = maxi(qi, k);
			}
			const int32_t s = seau_de(i);
			for (int bb = seau_debut(travail, m_sep, s - 1), fin = seau_debut(travail, m_sep, s + 2); bb < fin; bb++) {
				const int j = travail[bb];
				if (j <= i || decoupe_exclue(j) || !superposees(i, bi, j))
					continue;
				const int ri = racine_uf(pere, i), rj = racine_uf(pere, j);
				if (ri != rj)
					pere[ri] = (uint16_t)rj;
			}
		}
		int *suiv = malloc(nd * sizeof(int)), *tete = malloc(nd * sizeof(int)), *queue = malloc(nd * sizeof(int));
		int *membres = malloc(nd * sizeof(int));
		uint8_t *remplacee = calloc(nd ? nd : 1, 1);
		Morceaux mo = { NULL, NULL, 0, 0 };
		uint32_t *dec2 = NULL;
		if (suiv && tete && queue && membres && remplacee) {
			const uint16_t *dessin = travail + nd;   // separer : de dessous à dessus
			for (int i = 0; i < nd; i++)
				tete[i] = queue[i] = suiv[i] = -1;
			for (int a = 0; a < m_sep; a++) {
				const int f = dessin[a];
				if (decoupe_exclue(f))
					continue;
				const int r = racine_uf(pere, f);
				if (tete[r] < 0)
					tete[r] = f;
				else
					suiv[queue[r]] = f;
				queue[r] = f;
			}
			for (int r = 0; r < nd; r++) {
				if (tete[r] < 0 || suiv[tete[r]] < 0)
					continue;
				int nm = 0;
				for (int f = tete[r]; f >= 0; f = suiv[f])
					membres[nm++] = f;
				if (!decouper_groupe(membres, nm, &mo, remplacee)) {
					salle_ram_groupes_entiers++;
					for (int k = 0; k < nm; k++)   // rangs de separer dessinés par crans (rendu.c), pas en test égal
						if (DSV_DECOR_RANG(dec[membres[k]]))
							dec[membres[k]] |= DSV_DECOR_ENTIER;
					continue;
				}
				for (int k = 0; k < nm && !contour_fait; k++)
					if (!remplacee[membres[k]])
						dec[membres[k]] &= 0x3FFFFFu;   // ne recouvre rien : plus de rang (zones ; contour : rangs gardés)
			}
			int nrem = 0;
			for (int i = 0; i < nd; i++)
				nrem += remplacee[i];
			const int nd2 = nd - nrem + mo.n;
			const uint32_t shq = sizeof(DsvQuad) * (uint32_t)mo.n, shd = 4u * (uint32_t)(nd2 - nd);
			if (mo.n)
				dec2 = malloc(4 * (size_t)nd2);
			if (mo.n && dec2 && nq + mo.n <= (int)DSV_DECOR_QUAD(0xFFFFFFFFu) + 1 && nd2 <= 0xFFFF
			    && off_num + shq + shd + t_sep <= max) {
				int k = 0;
				for (int i = 0; i < nd; i++)
					if (!remplacee[i])
						dec2[k++] = dec[i];
				for (int m = 0; m < mo.n; m++)
					dec2[k++] = mo.e[m] | (uint32_t)(nq + m);
				memmove(b + off_pos + shq + shd, b + off_pos, off_num - off_pos);
				memmove(b + off_mod + shq, b + off_mod, off_dec - off_mod);
				memcpy(q + nq, mo.q, shq);
				off_mod += shq; off_act += shq; off_sd += shq; off_dec += shq; off_pos += shq + shd; off_num += shq + shd;
				mod = (DsvModele *)(b + off_mod);
				sd = b + off_sd;
				dec = (uint32_t *)(b + off_dec);
				pos = (int16_t (*)[3])(b + off_pos);
				memcpy(dec, dec2, 4 * (size_t)nd2);
				ps.entrees = dec;
				ps.poses = (const int16_t (*)[3])pos;
				nq += mo.n;
				nd = nd2;
				salle_ram_morceaux = mo.n;
				faite = true;
				if (off_num + t_sep > (uint32_t)salle_ram_pic)
					salle_ram_pic = off_num + t_sep;
			}
		}
		free(suiv); free(tete); free(queue); free(membres); free(remplacee); free(mo.q); free(mo.e); free(dec2);
	}
#endif
	if (!faite) {
		uint16_t *etat = rangs, *nouveau = travail + nd;
		int16_t r[4];
		int nr = 0;
		for (int j = 0; j < nd; j++) {
			etat[j] = (uint16_t)decouper(j, travail, m_sep, carte + 8, r);
			nr += etat[j] == 1;
		}
		const uint32_t sh = sizeof(DsvQuad) * (uint32_t)nr;
		if (nr && nq + nr <= (int)DSV_DECOR_QUAD(0xFFFFFFFFu) + 1 && off_num + sh + t_sep <= max) {
			memmove(b + off_mod + sh, b + off_mod, off_num - off_mod);
			off_mod += sh; off_act += sh; off_sd += sh; off_dec += sh; off_pos += sh; off_num += sh;
			mod = (DsvModele *)(b + off_mod);
			sd = b + off_sd;
			dec = (uint32_t *)(b + off_dec);
			pos = (int16_t (*)[3])(b + off_pos);
			ps.entrees = dec;
			ps.poses = (const int16_t (*)[3])pos;
			for (int j = 0; j < nd; j++)
				if (etat[j] == 1) {
					decouper(j, travail, m_sep, carte + 8, r);
					raccourcir(j, r, &q[nq]);
					nouveau[j] = (uint16_t)nq++;
				}
			for (int j = 0; j < nd; j++)
				if (etat[j] == 1)
					dec[j] = (dec[j] & ~0xFFFu) | nouveau[j];
			if (off_num + t_sep > (uint32_t)salle_ram_pic)
				salle_ram_pic = off_num + t_sep;
		}
		int n2 = 0;
		for (int j = 0; j < nd; j++)
			if (etat[j] != 2)
				dec[n2++] = dec[j];
		nd = n2;
	}
	salle_ram_decoupees = nd_avant - nd + (nq - nq0);   // diagnostic : supprimées + raccourcies
	poses_cour = NULL;
	mx += 2 * ELARGIR;
	int ech = 0;
	while (ech < 4 && ((int64_t)mx << (ech + 1)) < 32000 * 256)
		ech++;
	if (mx >= 32000 * 256)
		return SALLE_FORMAT;

	// textures utilisées (types posés, modèles, images des animations de la carte), triées par n° du jeu
	static uint8_t utilisee[NB_TEXTURES_JEU / 8];
	memset(utilisee, 0, sizeof(utilisee));
	for (int i = 0; i < nq; i++)
		utilisee[q[i].texture >> 3] |= 1 << (q[i].texture & 7);
	uint32_t sc = SCENES + 16 * carte;
	for (int k = 0; k < 4; k++) {
		int base_a = H16(sc + 4 * k), nb = hi(sc + 4 * k + 2)[0];
		if (base_a != 0xFFFF && nb && base_a < NB_TEXTURES_JEU && (utilisee[base_a >> 3] & (1 << (base_a & 7))))
			for (int t = base_a; t < base_a + nb && t < NB_TEXTURES_JEU; t++)
				utilisee[t >> 3] |= 1 << (t & 7);
	}
	// place des textures de la salle (n°, descripteurs, palettes : au plus une par texture), comptée avant d'écrire
	int nt_salle = 0;
	for (int t = 0; t < NB_TEXTURES_JEU; t++)
		nt_salle += (utilisee[t >> 3] >> (t & 7)) & 1;
	if (aligner(off_num + 2 * nt_salle) + (sizeof(DsvTexture) + 32) * nt_salle > max)
		return SALLE_MEMOIRE;
	u16 *num = (u16 *)(b + off_num);
	static u16 index[NB_TEXTURES_JEU];
	int nt = 0;
	for (int t = 0; t < NB_TEXTURES_JEU; t++)
		if (utilisee[t >> 3] & (1 << (t & 7))) {
			index[t] = nt;
			num[nt++] = t;
		}
	uint32_t off_tex = aligner(off_num + 2 * nt);
	DsvTexture *tex = (DsvTexture *)(b + off_tex);
	uint32_t off_pal = off_tex + sizeof(DsvTexture) * nt;
	static int16_t pal_index[256];
	memset(pal_index, 0xFF, sizeof(pal_index));
	int np_pal = 0;
	for (int i = 0; i < nt; i++) {
		uint32_t a = H16(DESCRIPTEURS + 4 * num[i]), c = H16(DESCRIPTEURS + 4 * num[i] + 2);
		int w, h, pal = ((c >> 10) | ((a & 3) << 6)) & 0xFF;
		taille_texture(num[i], &w, &h);
		if (pal_index[pal] < 0) {
			pal_index[pal] = np_pal;
			u16 *d = (u16 *)(b + off_pal + 32 * np_pal);  // couleur 0 transparente, puis 1 à 15
			d[0] = 0;
			for (int k = 1; k < 16; k++)
				d[k] = H16(B + 2 + 32 * pal + 2 * (k - 1));
			np_pal++;
		}
		int pw = 8, ph = 8, cl = 0, ch = 0;
		while (pw < w) { pw *= 2; cl++; }
		while (ph < h) { ph *= 2; ch++; }
		tex[i].code_l = cl;
		tex[i].code_h = ch;
		tex[i].largeur = w;
		tex[i].hauteur = h;
		tex[i].palette = pal_index[pal];
		tex[i].off_pixels = 0;                       // pixels : salle.c, textures absentes de la VRAM seulement
	}
	uint32_t fin = off_pal + 32 * np_pal;

	// quads DS : faces des types (élargies, rang 0 : il est ajouté à la pose), puis modèles (élargis sauf directs)
	for (int i = 0; i < nq; i++) {
		int32_t s[4][3];
		bool partie = i >= nq0, direct = !partie && q[i].uv[0][1];
		for (int c = 0; c < 4; c++)
			for (int k = 0; k < 3; k++)
				s[c][k] = q[i].s[c][k] * 256;
		quad_ds(&q[i], s, ech, !direct && !partie, index[q[i].texture], partie);
	}
	// poses dans le repère DS (x et z échangés), à l'échelle
	for (int i = 0; i < np; i++) {
		int32_t v[3];
		for (int k = 0; k < 3; k++) {
			v[2 - k] = (int32_t)pos[i][k] << ech;
			if (v[2 - k] < -32768 || v[2 - k] > 32767)
				return SALLE_FORMAT;
		}
		for (int k = 0; k < 3; k++)
			pos[i][k] = (int16_t)v[k];
	}
#ifdef ZONE_HORS_DS
	{   // coins ouverts cousus : triangles ajoutés après les quads (comptés comme morceaux), entrées en fin de décor
		DsvQuad *cq;
		uint32_t *ce;
		const int k = coins_coudre(q, dec, nd, (const int16_t (*)[3])pos, ech, &cq, &ce);
		const uint32_t shq = sizeof(DsvQuad) * (uint32_t)k, shd = 4u * (uint32_t)k;
		salle_ram_coutures = 0;
		if (k && nq + k <= (int)DSV_DECOR_QUAD(0xFFFFFFFFu) + 1 && nd + k <= 0xFFFF
		    && aligner(fin + shq + shd) + 4 * (uint32_t)(nd + k) <= max) {
			memmove(b + off_pos + shq + shd, b + off_pos, fin - off_pos);
			memmove(b + off_mod + shq, b + off_mod, off_pos - off_mod);
			memcpy(q + nq, cq, shq);
			off_mod += shq; off_act += shq; off_sd += shq; off_dec += shq;
			off_pos += shq + shd; off_num += shq + shd; off_tex += shq + shd; off_pal += shq + shd; fin += shq + shd;
			mod = (DsvModele *)(b + off_mod);
			sd = b + off_sd;
			dec = (uint32_t *)(b + off_dec);
			pos = (int16_t (*)[3])(b + off_pos);
			for (int m = 0; m < k; m++)
				dec[nd + m] = ce[m] | (uint32_t)(nq + m);
			nq += k;
			nd += k;
			salle_ram_coutures = k;
		}
		free(cq); free(ce);
	}
#endif
	if (aligner(fin) + 4 * (uint32_t)nd <= max) {
		s16 rangs[DSV_DECOR_RANGS][3];
		salle_rangs(ech, rangs);
		ranger_decor(dec, nd, (uint32_t *)(b + aligner(fin)), q, (const int16_t (*)[3])pos, (const int16_t (*)[3])rangs);
		if (aligner(fin) + 4 * (uint32_t)nd > (uint32_t)salle_ram_pic)
			salle_ram_pic = aligner(fin) + 4 * nd;
	}
	if (fin > (uint32_t)salle_ram_pic)
		salle_ram_pic = fin;

	// acteurs : (type, modèle, z, y, x, drapeaux, mot 5) ; mot 5 bit 0x40 = zone de passage invisible [supposé, export]
	DsvActeur *ac = (DsvActeur *)(b + off_act);
	int ia = 0;
	for (uint32_t p = pa; H16(p) != 0xFFFF; p += 12) {
		int t = H16(p);
		u16 modele = MODELE_AUCUN;
		if (acteur_modele(C, p) && (avec_modele[t >> 3] & (1 << (t & 7)))) {
			modele = 0;
			for (int u = 0; u < t; u++)
				if (avec_modele[u >> 3] & (1 << (u & 7)))
					modele++;
		}
		u16 drap = H16(p + 8), m5 = H16(p + 10);
		ac[ia].type = t;
		ac[ia].modele = modele;
		ac[ia].x = (int16_t)(h16(p + 6) * 4);           // x et z échangés, comme les quads
		ac[ia].y = (int16_t)(h16(p + 4) * 4);
		ac[ia].z = (int16_t)(h16(p + 2) * 4);
		ac[ia].drapeaux = drap | (m5 & 0x40 ? ACTEUR_INVISIBLE : 0);
		ac[ia].mot5 = m5;
		ac[ia].rien = 0;
		ia++;
	}

	// Quads rangés [faces des types][morceaux et faces raccourcies][modèles] (ils étaient faits avant, puis les morceaux après les
	// modèles) : tout ce qui précède le 1er quad de modèle ne dépend que du décor. Deux salles au même décor ont alors ces octets
	// identiques et salle.c ne les lit qu'une fois dans un groupe (décor commun, docs/chargement_salles.md §6). Rotation sur place
	// de [ntd, nq) ; entrées du décor et modèles renumérotés ; sommets directs inchangés (indexés depuis le 1er quad de modèle) ;
	// mêmes faces, même ordre de dessin.
	const int n_mor = nq - nq0;
	if (n_mor && nm) {
		quads_inverser(q + ntd, nm);
		quads_inverser(q + nq0, n_mor);
		quads_inverser(q + ntd, nq - ntd);
		for (int i = 0; i < nd; i++)
			if ((int)DSV_DECOR_QUAD(dec[i]) >= nq0)
				dec[i] = (dec[i] & ~0xFFFu) | (DSV_DECOR_QUAD(dec[i]) - (uint32_t)nm);
		for (int k = 0; k < k_mod; k++)
			mod[k].debut = (uint16_t)(mod[k].debut + n_mor);
	}

	memcpy(et->magie, "DSV2", 4);
	et->echelle = ech;
	et->nb_textures = nt;
	et->nb_palettes = np_pal;
	et->nb_quads = nq;
	et->nb_quads_decor = ntd + n_mor;   // quads hors modèles
	et->nb_modeles = nt_mod;
	et->nb_acteurs = na;
	et->options = DSV_SOMMETS_DIRECTS | DSV_NUMEROS_TEXTURES;
	et->off_textures = off_tex;
	et->off_palettes = off_pal;
	et->off_quads = off_quads;
	et->off_modeles = off_mod;
	et->off_acteurs = off_act;
	et->off_decor = off_dec;
	et->off_poses = off_pos;
	et->nb_decor = nd;
	et->nb_poses = np;
	*taille = fin;
	return SALLE_OK;
}
