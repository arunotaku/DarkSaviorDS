// Vérificateur des salles (fil « Évaluer la pré-construction des salles DS ») : construit chaque salle des cartes 008-107 avec le
// code de la DS (ds/source/salle_ram.c, compilé pour le PC) et liste, salle par salle :
//  - taille construite et pic du tampon (SALLE_TAMPON_TAILLE) ;
//  - faces superposées dans le même plan (donnees_jeu.md « Tri des faces ») : décor / décor séparées par separer (rangs
//    différents) ou non, acteur / décor (separer ne voit pas les acteurs ; acteurs à la place de leur table, que le jeu peut changer :
//    type 142 de 011_00 posé à y 448 par la table, contre le mur x = 64 en jeu) ; contenues ou partielles ;
//    « cachées » = face du décor contenue dans une face opaque (texture sans couleur 0) de rang plus haut : jamais visible ;
//  - jonctions en T du décor (sommet d'une face posé à l'intérieur d'une arête d'une autre) et fentes (sommet à moins d'une unité
//    d'une arête sans la toucher) : seules causes de trous entre quads sur la DS (rastérisation exacte, ELARGIR = 0) ;
//  - lignes de la zone décor de la VRAM (salle.c, rangement neuf) : salle seule, contre 1312 lignes sur DS (plus haute : la
//    salle ne s'affiche pas) ;
//  - groupes sans fondu (liens_salles.h : portes et scripts mode 4), préparés par salle.c comme sur DS depuis chaque salle
//    d'entrée (salles lues dans les fichiers écrits ici) : tampon (SALLE_TAMPON_TAILLE) et lignes de VRAM ; groupe en partie =
//    premières salles seulement ; plan B = salle seule (voisines reconstruites au passage) ;
//  - doublons : salles construites identiques octet pour octet, pixels de leurs textures compris ;
//  - place visée en ROM pour des salles pré-construites : salles sans doublon + textures sans doublon, réduites selon
//    reglages/reductions.xml, contre la partie pixels des cartes (0x800-0x40000) qui serait retirée.
// Calculs du vérificateur en double (outil hors DS) ; la salle elle-même est celle de la DS. Unités : unités du jeu.
// Usage : sh outils/verifier_salles/lancer.sh  ->  extrait/verifier_salles.txt, verifier_salles_details.txt,
//         verifier_textures.txt ; avertissements VRAM sur la sortie (construire.sh).
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "salle_ram.h"
#include "salle_fichier.h"
#include "reglages_reductions.h"

// salle.c compilé avec ZONE_HORS_DS (zone décor sans limite de hauteur) : rangement des textures du groupe comme sur DS
extern bool salle_seule;
extern int salle_groupe_voulu;
extern u16 salle_groupe_liste[];
extern int salle_groupe_echec, salle_groupe_causes;
void salle_zone_neuve(void);
void salle_zone_hauteur(int lignes);   // salle.c hors DS : hauteur de la zone décor (DECOR_LIGNES sans limite, ou celle de la DS)
#define DECOR_LIGNES_DS 1312   // salle.c sur DS
// Plans des groupes (salle.c) : faits ici (salle_plan_produire, voisines et essais), écrits dans salles.pak, puis relus comme la DS
extern bool salle_plan_produire;
extern int salle_envois_sans_pixels;
int salle_plan_demi(const u16 **demi);
long salle_reduction_pixels(int fichier, int numero);

#define MODE_TRI(q) (((q)->drapeaux >> 2) & 3)   // rendu.c
#define TOL_PLAN 0.5     // unités du jeu : écart au plan pour « même plan »
#define TOL_T    0.25    // jonction en T : sommet à moins de TOL_T de l'arête
#define TOL_FENTE 1.0    // fente : sommet entre TOL_T et TOL_FENTE de l'arête
#define AIRE_MIN 0.5     // unités du jeu au carré : recouvrement plus petit ignoré

static uint8_t *lire(const char *n, long *l) {
	FILE *f = fopen(n, "rb"); if (!f) return 0; fseek(f, 0, SEEK_END); *l = ftell(f); fseek(f, 0, SEEK_SET);
	uint8_t *b = malloc(*l); if (fread(b, 1, *l, f) != (size_t)*l) exit(1); fclose(f); return b; }
#define SALLES_JEU_O (A(0x06020348u) - 0x06000000u)   // salle globale -> carte - 8, salle (table de PROGRAM.002, disque choisi)
static void be32(uint32_t a, uint32_t v) { uint8_t *p = saturn_hi + a - 0x06000000; p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }
static uint64_t fnv(uint64_t h, const void *d, size_t n) {
	const uint8_t *p = d; for (size_t i = 0; i < n; i++) { h ^= p[i]; h *= 0x100000001B3ull; } return h; }

// réductions : même choix que salle.c (reduction_ligne, reduction_chercher)
static int reduite(int fichier, int salle, int numero) {
	int ligne = 0xFFFF;
	for (int i = 0; i < REDUCTIONS_SALLES_NB; i++)
		if (REDUCTIONS_SALLES[i].fichier == fichier && REDUCTIONS_SALLES[i].salle == salle) ligne = salle;
	for (int i = 0; i < REDUCTIONS_NB; i++) {
		int rs = REDUCTIONS[i].salle == REDUCTION_TOUTE ? 0xFFFF : REDUCTIONS[i].salle;
		if (REDUCTIONS[i].fichier == fichier && rs == ligne && REDUCTIONS[i].numero == numero) return 1;
	}
	return 0;
}

// --- faces de la salle en coordonnées du monde (unités du jeu, repère DS : x et z échangés) ------------------------------
typedef struct {
	double v[4][3], n[3], d, aire, mn[3], mx[3], e;
	int ref, acteur, rang, transp, opaque, texture;
	int16_t s[4][3], uv[4][2]; uint16_t tex, drap;   // face posée telle que separer la voit (unités du tampon)   // ref : entrée du décor, ou n° de quad du modèle (acteur >= 0)
} Face;
static Face *fs; static int nf, nf_max;

static void face_ajouter(const DsvQuad *q, const int32_t o[3], int ech, int ref, int acteur, int rang, int opaque, int texture) {
	if (nf == nf_max) { nf_max = nf_max ? 2 * nf_max : 4096; fs = realloc(fs, nf_max * sizeof(Face)); }
	Face *f = &fs[nf];
	double e = (double)(1 << ech);
	for (int c = 0; c < 4; c++) for (int k = 0; k < 3; k++) f->v[c][k] = (q->s[c][k] + o[k]) / e;
	double a[3], b[3];
	for (int k = 0; k < 3; k++) { a[k] = f->v[2][k] - f->v[0][k]; b[k] = f->v[3][k] - f->v[1][k]; }
	f->n[0] = a[1] * b[2] - a[2] * b[1]; f->n[1] = a[2] * b[0] - a[0] * b[2]; f->n[2] = a[0] * b[1] - a[1] * b[0];
	double l = sqrt(f->n[0] * f->n[0] + f->n[1] * f->n[1] + f->n[2] * f->n[2]);
	f->aire = l / 2;
	if (l > 1e-9) for (int k = 0; k < 3; k++) f->n[k] /= l;
	f->d = 0;
	for (int c = 0; c < 4; c++) for (int k = 0; k < 3; k++) f->d += f->n[k] * f->v[c][k] / 4;
	for (int k = 0; k < 3; k++) {
		f->mn[k] = f->mx[k] = f->v[0][k];
		for (int c = 1; c < 4; c++) { if (f->v[c][k] < f->mn[k]) f->mn[k] = f->v[c][k]; if (f->v[c][k] > f->mx[k]) f->mx[k] = f->v[c][k]; }
	}
	f->ref = ref; f->acteur = acteur; f->rang = rang; f->transp = (q->drapeaux & QUAD_TRANSP) != 0; f->opaque = opaque;
	f->texture = texture;
	f->e = e; f->tex = q->texture; f->drap = q->drapeaux;
	for (int c = 0; c < 4; c++) { for (int k = 0; k < 3; k++) f->s[c][k] = (int16_t)(q->s[c][k] + o[k]); f->uv[c][0] = q->uv[c][0]; f->uv[c][1] = q->uv[c][1]; }
	nf++;
}

// aire de l'intersection de deux quads du même plan, projetés sur le plan des deux axes hors de la composante dominante
typedef struct { double x, y; } P2;
static int decouper(const P2 *in, int n, P2 a, P2 b, P2 *out) {   // garde le côté gauche de a -> b
	int m = 0;
	for (int i = 0; i < n; i++) {
		P2 p = in[i], q = in[(i + 1) % n];
		double sp = (b.x - a.x) * (p.y - a.y) - (b.y - a.y) * (p.x - a.x), sq = (b.x - a.x) * (q.y - a.y) - (b.y - a.y) * (q.x - a.x);
		if (sp >= 0) out[m++] = p;
		if ((sp >= 0) != (sq >= 0)) { double t = sp / (sp - sq); out[m++] = (P2){ p.x + t * (q.x - p.x), p.y + t * (q.y - p.y) }; }
	}
	return m;
}
static double aire2(const P2 *p, int n) { double s = 0; for (int i = 0; i < n; i++) s += p[i].x * p[(i + 1) % n].y - p[(i + 1) % n].x * p[i].y; return s / 2; }
static void projeter(const Face *f, int ax, int ay, P2 *p) {
	for (int c = 0; c < 4; c++) p[c] = (P2){ f->v[c][ax], f->v[c][ay] };
	if (aire2(p, 4) < 0) { P2 t = p[1]; p[1] = p[3]; p[3] = t; }
}
static double recouvrement(const Face *f, const Face *g) {
	int dom = 0;
	for (int k = 1; k < 3; k++) if (fabs(f->n[k]) > fabs(f->n[dom])) dom = k;
	int ax = dom == 0 ? 1 : 0, ay = dom == 2 ? 1 : 2;
	P2 a[4], b[4], t1[16], t2[16];
	projeter(f, ax, ay, a); projeter(g, ax, ay, b);
	int n = 4; memcpy(t1, a, sizeof a);
	for (int i = 0; i < 4 && n; i++) { n = decouper(t1, n, b[i], b[(i + 1) % 4], t2); memcpy(t1, t2, n * sizeof(P2)); }
	return n < 3 ? 0 : fabs(aire2(t1, n)) / fabs(f->n[dom]);   // aire dans le plan
}
static int meme_plan(const Face *f, const Face *g) {
	if (f->aire < 1e-6 || g->aire < 1e-6) return 0;
	double c = f->n[0] * g->n[0] + f->n[1] * g->n[1] + f->n[2] * g->n[2];
	if (fabs(c) < 0.9999) return 0;
	for (int k = 0; k < 4; k++) {
		double e = f->n[0] * g->v[k][0] + f->n[1] * g->v[k][1] + f->n[2] * g->v[k][2] - f->d;
		if (fabs(e) > TOL_PLAN) return 0;
	}
	return 1;
}
static int boites(const Face *f, const Face *g, double t) {
	for (int k = 0; k < 3; k++) if (f->mn[k] > g->mx[k] + t || g->mn[k] > f->mx[k] + t) return 0;
	return 1;
}

// Pourquoi separer (salle_ram.c, comparer) n'a pas donné deux rangs différents à deux faces superposées du même plan :
// identique = mêmes sommets, texture, drapeaux (sautée, même image) ; identique_uv = idem mais uv différents (sautée à tort) ;
// distance = plans à plus de 6 unités du jeu ; normale = produit < 0,999 ; boite = recouvrement des boîtes refusé (marge 1) ;
// rang = paire vue, rangs égaux à la fin (propagation) ; plafond = rang 31.
enum { C_IDENT, C_IDENT_UV, C_DIST, C_NORM, C_BOITE, C_RANG, C_PLAFOND, C_NB };
static const char *const CAUSES[C_NB] = { "identique", "identique_uv", "distance", "normale", "boite", "rang", "plafond" };
static int cause_non_separee(const Face *f, const Face *g) {
	if (f->tex == g->tex && f->drap == g->drap && !memcmp(f->s, g->s, sizeof f->s))
		return memcmp(f->uv, g->uv, sizeof f->uv) ? C_IDENT_UV : C_IDENT;
	const double sg = f->n[0] * g->n[0] + f->n[1] * g->n[1] + f->n[2] * g->n[2] < 0 ? -1 : 1;   // faces dos à dos : même plan
	if (fabs(f->d - sg * g->d) > 6) return C_DIST;   // unités du jeu, comme separer
	if (fabs(f->n[0] * g->n[0] + f->n[1] * g->n[1] + f->n[2] * g->n[2]) < 0.999) return C_NORM;
	int dom = 0;
	for (int k = 1; k < 3; k++) if (fabs(f->n[k]) > fabs(f->n[dom])) dom = k;
	for (int k = 0; k < 3; k++) {
		if (k == dom) continue;
		int fmn = f->s[0][k], fmx = fmn, gmn = g->s[0][k], gmx = gmn;
		for (int c = 1; c < 4; c++) {
			if (f->s[c][k] < fmn) fmn = f->s[c][k]; if (f->s[c][k] > fmx) fmx = f->s[c][k];
			if (g->s[c][k] < gmn) gmn = g->s[c][k]; if (g->s[c][k] > gmx) gmx = g->s[c][k];
		}
		if (!(fmn < gmx - f->e && gmn < fmx - f->e)) return C_BOITE;   // marge 1 unité du jeu
	}
	return f->rang >= DSV_DECOR_RANGS - 1 ? C_PLAFOND : C_RANG;
}
static long causes[C_NB], ac_dessus; static int rangs_max; static char rangs_max_nom[12];

// --- jonctions en T ---------------------------------------------------------------------------------------------------
typedef struct { double p[3]; int face; } Sommet;
static int par_x(const void *a, const void *b) { double d = ((const Sommet *)a)->p[0] - ((const Sommet *)b)->p[0]; return d < 0 ? -1 : d > 0; }

// --- textures sans doublon (ROM visée) ----------------------------------------------------------------------------------
typedef struct { uint64_t h; uint32_t octets; } TexU;
static TexU *tu; static int ntu, ntu_max;
static void tex_unique(uint64_t h, uint32_t octets) {
	for (int i = 0; i < ntu; i++) if (tu[i].h == h) return;
	if (ntu == ntu_max) { ntu_max = ntu_max ? 2 * ntu_max : 4096; tu = realloc(tu, ntu_max * sizeof(TexU)); }
	tu[ntu++] = (TexU){ h, octets };
}
typedef struct { uint64_t h; char nom[12]; uint32_t taille; } SalleU;
static SalleU su[1024]; static int nsu;

// Partie décor d'une salle (DsrEnTete.decor) : quads hors modèles, puis entrées, poses, n°, textures, palettes. Empreinte unique
// par contenu dans une carte : deux salles de la carte au même contenu ont la même ; une empreinte déjà vue pour un autre contenu
// vaut 0 (pas de partage). salle.c ne lit qu'une fois le décor commun à plusieurs salles d'un groupe.
typedef struct { uint32_t h, n; uint8_t *p; int salle; } DecorVu;
static DecorVu decors[64];
static int nb_decors, decors_carte = -1, decor_communs, decor_collisions;
static uint32_t decor_empreinte(int carte, int s, const uint8_t *b, uint32_t taille, int *proprio) {
	*proprio = -1;   // salle de la carte au même décor, déjà écrite
	if (carte != decors_carte) {
		for (int i = 0; i < nb_decors; i++)
			free(decors[i].p);
		nb_decors = 0;
		decors_carte = carte;
	}
	const DsvEnTete *et = (const DsvEnTete *)b;
	const uint32_t a1 = sizeof(DsvQuad) * et->nb_quads_decor, n = a1 + (taille - et->off_decor);
	uint8_t *p = malloc(n);
	memcpy(p, b + et->off_quads, a1);
	memcpy(p + a1, b + et->off_decor, taille - et->off_decor);
	uint32_t h = 0x811C9DC5u;
	for (uint32_t i = 0; i < n; i++)
		h = (h ^ p[i]) * 0x01000193u;
	if (!h)
		h = 1;
	for (int i = 0; i < nb_decors; i++)
		if (decors[i].h == h) {
			const bool meme = decors[i].n == n && !memcmp(decors[i].p, p, n);
			free(p);
			if (meme) {
				decor_communs++;
				*proprio = decors[i].salle;
			}
			else
				decor_collisions++;
			return meme ? h : 0;
		}
	if (nb_decors == 64) {   // non suivie : pas de partage (aucune collision possible)
		free(p);
		return 0;
	}
	decors[nb_decors++] = (DecorVu){ h, n, p, s };
	return h;
}

// Vérification du décor commun (docs/chargement_salles.md §6) : ces salles, comparées à leur fichier d'avant le rangement
// [décor][morceaux][modèles] (extrait/reference_salles, copié le 05/12 depuis la construction du 04/12), doivent donner les mêmes
// faces posées (quad, pose, rang dans l'ordre des entrées), modèles (quads et sommets directs), acteurs, textures et palettes.
// Écart : le vérificateur échoue et le construire s'arrête. Changement voulu du décor : vider extrait/reference_salles.
static const char *const PARTAGE_VERIFIEES[] = { "030_00", "030_06", "100_05", "100_07", "100_08", "082_01", "082_02" };
#define PARTAGE_NB ((int)(sizeof(PARTAGE_VERIFIEES) / sizeof(PARTAGE_VERIFIEES[0])))
static int partage_vues, partage_ecarts, partage_sans_ref;
// Autre disque que l'USA d'origine (construire.sh : DS_DISQUE_USA_ORIGINE=0, ex. ISO traduite dont la carte 030 vient du JP) :
// les références ont été faites sur l'USA, la comparaison n'a pas de sens ; vérification sautée.
static bool partage_autre_disque;
static char partage_dossier[512];
// État court lu par construire.sh (journal) : « ERREUR salle : texte » et « GROUPE salle prêtes voulues manque »
static FILE *fe;
static void canon(const uint8_t *v, uint64_t h[4]) {
	const DsvEnTete *et = (const DsvEnTete *)v;
	const DsvQuad *q = (const DsvQuad *)(v + et->off_quads);
	const uint32_t *dec = (const uint32_t *)(v + et->off_decor);
	const uint8_t *pos = v + et->off_poses, *ac = v + et->off_acteurs;
	const uint8_t *sd = ac + sizeof(DsvActeur) * et->nb_acteurs;
	const DsvModele *md = (const DsvModele *)(v + et->off_modeles);
	const int nt = et->nb_textures;
	for (int k = 0; k < 4; k++)
		h[k] = 0xCBF29CE484222325ull;
	h[0] = fnv(h[0], &et->echelle, 2);
	h[0] = fnv(h[0], &et->nb_decor, 2);
	for (int i = 0; i < et->nb_decor; i++) {
		const uint32_t e = dec[i], r = e >> 22;
		h[0] = fnv(h[0], &q[DSV_DECOR_QUAD(e)], sizeof(DsvQuad));
		h[0] = fnv(h[0], pos + 6 * DSV_DECOR_POSE(e), 6);
		h[0] = fnv(h[0], &r, 4);
	}
	h[1] = fnv(h[1], &et->nb_modeles, 2);
	for (int k = 0; k < et->nb_modeles; k++) {
		h[1] = fnv(h[1], &md[k].nombre, 2);
		h[1] = fnv(h[1], &md[k].dessus, 2);
		for (int i = md[k].debut; i < md[k].debut + md[k].nombre; i++) {
			h[1] = fnv(h[1], &q[i], sizeof(DsvQuad));
			h[1] = fnv(h[1], sd + 4 * (i - et->nb_quads_decor), 4);   // sommets directs : depuis le 1er quad de modèle
		}
	}
	h[2] = fnv(h[2], ac, sizeof(DsvActeur) * et->nb_acteurs);
	h[3] = fnv(h[3], v + et->off_textures - ((2 * nt + 3) & ~3), 2 * nt);
	h[3] = fnv(h[3], v + et->off_textures, sizeof(DsvTexture) * nt);
	h[3] = fnv(h[3], v + et->off_palettes, 32 * et->nb_palettes);
}
static void partage_verifier(const char *nom, const uint8_t *b, FILE *fr) {
	int k = 0;
	while (k < PARTAGE_NB && strcmp(PARTAGE_VERIFIEES[k], nom))
		k++;
	if (k == PARTAGE_NB || partage_autre_disque)
		return;
	char c[700];
	snprintf(c, sizeof c, "%s/reference_salles/%s.dsr", partage_dossier, nom);
	long l;
	uint8_t *r = lire(c, &l);
	if (!r) {
		partage_sans_ref++;
		return;
	}
	// références : DSR1 (en-tête de 16) ou DSR2 (20), plages de 8 octets ; DSR3 : plages compactées
	const uint32_t np = *(const uint32_t *)(r + 8);
	const bool dsr3 = !memcmp(r, "DSR3", 4);
	const uint32_t hd = !memcmp(r, "DSR1", 4) ? 16 : dsr3 ? sizeof(DsrEnTete) : DSR2_ENTETE;
	uint64_t a[4], n[4];
	canon(r + hd + (dsr3 ? ((const DsrEnTete *)r)->octets_plages : sizeof(DsrPlage) * np), a);
	canon(b, n);
	static const char *const P[4] = { "faces posées du décor", "modèles", "acteurs", "textures et palettes" };
	partage_vues++;
	for (int i = 0; i < 4; i++)
		if (a[i] != n[i]) {
			fprintf(fr, "ÉCART décor commun %s : %s différents de la référence (extrait/reference_salles)\n", nom, P[i]);
			partage_ecarts++;
			if (fe) fprintf(fe, "ERREUR %s : décor commun : %s ≠ référence\n", nom, P[i]);
			break;
		}
	free(r);
}

// salles.pak (salle_fichier.h) : écrit carte par carte, bloc de la carte et en-tête mis à jour après chaque salle ; salle.c le relit
// comme la DS (salle seule, groupes, plans).
static FILE *pk;
static uint32_t pk_fin = sizeof(PakEnTete), pk_bloc;
static PakCarte pk_c;
static PakSalle pk_s[PAK_SALLES_MAX];
static long pk_partage;              // octets du décor commun rangés une seule fois (non écrits)
static long pk_textures;             // octets des pixels et index des textures
static long pk_plages;               // octets des plages compactées (DSR3)
static void pk_poser(uint32_t off, const void *d, uint32_t n) {
	if (fseek(pk, (long)off, SEEK_SET) || fwrite(d, 1, n, pk) != n) { fprintf(stderr, "salles.pak : écriture impossible\n"); exit(1); }
}
static void pk_ecrire(const void *d, uint32_t n) {
	pk_poser(pk_fin, d, n);
	pk_fin += n;
}
static void pk_carte_maj(int fichier) {   // bloc de la carte et sa place dans l'en-tête, relus par salle.c
	pk_poser(pk_bloc, &pk_c, sizeof pk_c);
	pk_poser(pk_bloc + sizeof pk_c, pk_s, sizeof(PakSalle) * pk_c.nb_salles);
	pk_poser(offsetof(PakEnTete, carte) + 4 * (uint32_t)fichier, &pk_bloc, 4);
	fflush(pk);
	salle_pak_oublier();
}

// Salle b (taille octets) précédée des plages de RAM lues par salle_ram_construire et de leur empreinte ; la DS la charge à la
// place de construire la salle. Décor commun : en-tête DSV2 et partie propre seulement (salle_fichier.h). Renvoie le nombre de
// plages (-1 : trop).
#define PLAGES_MAX 65536
static int dsr_ecrire(int carte, int s, const uint8_t *b, uint32_t taille, long *octets) {
	static DsrPlage p[PLAGES_MAX];
	int n = salle_lues_plages(p, PLAGES_MAX);
	if (n < 0) return -1;
	DsrEnTete e;
	memcpy(e.magie, DSR_MAGIE, 4);
	e.nb_plages = (uint32_t)n;
	e.taille = taille;
	e.empreinte = salle_fichier_empreinte(DSR_EMPREINTE_DEBUT, p, (uint32_t)n);
	int proprio;
	e.decor = decor_empreinte(carte, s, b, taille, &proprio);
	// plages compactées (salle_fichier.h, DSR3) : écart depuis la fin de la précédente, longueur, en varint
	static uint8_t pc[PLAGES_MAX * 10];
	uint32_t npc = 0, fin = 0;
	for (int i = 0; i < n; i++) {
		uint32_t v[2] = { p[i].adresse - fin, p[i].longueur };
		fin = p[i].adresse + p[i].longueur;
		for (int j = 0; j < 2; j++) {
			do {
				pc[npc++] = (uint8_t)((v[j] & 0x7F) | (v[j] > 0x7F ? 0x80 : 0));
				v[j] >>= 7;
			} while (v[j]);
		}
	}
	e.octets_plages = npc;
	const uint32_t o = pk_fin;
	pk_ecrire(&e, sizeof e);
	pk_ecrire(pc, npc);
	pk_plages += npc;
	if (proprio >= 0) {
		const DsvEnTete *et = (const DsvEnTete *)b;
		const uint32_t q = et->off_quads + sizeof(DsvQuad) * et->nb_quads_decor;
		pk_ecrire(b, sizeof(DsvEnTete));
		pk_ecrire(b + q, et->off_decor - q);
		pk_partage += (long)(taille - sizeof(DsvEnTete) - (et->off_decor - q));
	} else
		pk_ecrire(b, taille);
	pk_s[s] = (PakSalle){ o, 0, (uint8_t)(proprio >= 0 ? proprio : 0xFF), { 0, 0, 0 } };
	pk_carte_maj(carte);
	*octets += (long)(pk_fin - o);
	return n;
}

// Textures de la carte : pixels de chaque texture utilisée par une salle de la carte (images des animations comprises), mêmes
// octets que dans le fichier de la carte m (lm octets), et réduits (reductions.bin, red) pour celles que reglages/reductions.xml
// réduit dans une salle de la carte ; puis l'index (PakCarte.textures). La DS ne lit plus PROGRAM.0xx pour les pixels du décor.
// Pixels déjà écrits dans le pak (toutes cartes) : une texture au contenu identique (même taille, mêmes octets) n'est écrite qu'une
// fois, l'index des autres cartes pointe dessus (la DS ne lit les pixels que par leur position). 17,7 -> 4,9 Mo [mesuré].
typedef struct { uint64_t h; uint32_t off, n; uint8_t *px; } PixelsVus;
#define PIXELS_VUS (1 << 16)   // puissance de 2, plus que le nombre de textures distinctes (~8 000)
static PixelsVus pixels_vus[PIXELS_VUS];
static long pk_textures_partagees;   // octets non écrits (déjà dans le pak)
static uint32_t pixels_ecrire(const uint8_t *px, uint32_t n) {
	uint64_t h = 0xCBF29CE484222325ull;
	for (uint32_t k = 0; k < n; k++)
		h = (h ^ px[k]) * 0x100000001B3ull;
	h ^= n;
	for (uint32_t i = (uint32_t)h & (PIXELS_VUS - 1);; i = (i + 1) & (PIXELS_VUS - 1)) {
		PixelsVus *v = &pixels_vus[i];
		if (!v->px) {
			v->h = h; v->n = n; v->off = pk_fin;
			v->px = malloc(n);
			if (!v->px) { fprintf(stderr, "mémoire\n"); exit(1); }
			memcpy(v->px, px, n);
			pk_ecrire(px, n);
			return v->off;
		}
		if (v->h == h && v->n == n && !memcmp(v->px, px, n)) {
			pk_textures_partagees += n;
			return v->off;
		}
	}
}

static void textures_ecrire(int carte, const uint8_t *m, long lm, const uint8_t *utilisee, const uint8_t *red, long lred) {
	static uint32_t idx[PAK_TEXTURES], idx_demi[PAK_TEXTURES];
	memset(idx, 0, sizeof idx);
	memset(idx_demi, 0, sizeof idx_demi);
	bool demi = false;
	const uint32_t debut = pk_fin;
	static uint8_t px[128 * 128 / 2];   // plus grande texture : 128 x 128, 4 bits par pixel
	for (int t = 0; t < PAK_TEXTURES; t++) {
		if (!utilisee[t]) continue;
		uint32_t c = (m[4 * t + 2] << 8) | m[4 * t + 3];
		uint32_t w = (((c >> 6) & 15) + 1) * 8, h = ((c & 63) + 1) * 2, oct = w * h / 2;   // comme salle_ram.c taille_texture, 4 bits par pixel
		long off = (long)(((m[4 * t] << 8) | m[4 * t + 1]) & 0xFFFC) * 8 - 0x7800;   // comme salle.c pixels_position
		for (uint32_t k = 0; k < oct; k++) {   // hors du fichier : 0
			long o = off + (long)k;
			px[k] = off >= 0 && o < lm ? m[o] : 0;
		}
		idx[t] = pixels_ecrire(px, oct);
		long r = salle_reduction_pixels(carte, t);
		if (r >= 0) {
			oct = (w / 2) * (h / 2) / 2;
			for (uint32_t k = 0; k < oct; k++)
				px[k] = r + (long)k < lred ? red[r + k] : 0;
			idx_demi[t] = pixels_ecrire(px, oct);
			demi = true;
		}
	}
	pk_c.textures = pk_fin;
	pk_ecrire(idx, sizeof idx);
	pk_c.demi = demi ? pk_fin : 0;
	if (demi)
		pk_ecrire(idx_demi, sizeof idx_demi);
	pk_carte_maj(carte);
	pk_textures += (long)(pk_fin - debut);
}

int main(int argc, char **argv) {
	const char *d = argc > 1 ? argv[1] : "ds/nitrofiles/disque";
	FILE *fr = fopen(argc > 2 ? argv[2] : "extrait/verifier_salles.txt", "w");
	FILE *fd = fopen(argc > 3 ? argv[3] : "extrait/verifier_salles_details.txt", "w");
	FILE *ft = fopen(argc > 4 ? argv[4] : "extrait/verifier_textures.txt", "w");   // textures de chaque salle (planches)
	const char *chemin_pak = argc > 5 ? argv[5] : "ds/nitrofiles/salles.pak";   // salles, textures et plans pour la ROM
	long dsr_octets = 0; int dsr_nb = 0, dsr_plages_max = 0; char dsr_plages_nom[12] = "";
	long mor_tot = 0, mor_entiers = 0, mor_contour = 0; int mor_max = 0; char mor_nom[12] = "";   // faces superposées découpées (salle_ram.c)
	long lred = 0;   // pixels des textures réduites (reglages_reductions.py), rangés dans salles.pak
	uint8_t *red = lire(argc > 6 ? argv[6] : "extrait/reductions.bin", &lred);
	if (!red) { fprintf(stderr, "reductions.bin introuvable\n"); return 1; }
	int dst_nb = 0;
	static uint8_t carte_tex[512];   // textures utilisées par les salles de la carte en cours
	if (!fr || !fd || !ft) { fprintf(stderr, "sorties impossibles\n"); return 1; }
	{   // dossier du rapport (extrait/) : références du décor commun
		const char *rapport = argc > 2 ? argv[2] : "extrait/verifier_salles.txt", *sl = strrchr(rapport, '/');
		snprintf(partage_dossier, sizeof partage_dossier, "%.*s", sl ? (int)(sl - rapport) : 1, sl ? rapport : ".");
		char c[600];
		snprintf(c, sizeof c, "%s/salles_etat.txt", partage_dossier);
		fe = fopen(c, "w");
		if (!fe) { fprintf(stderr, "%s : écriture impossible\n", c); return 1; }
		const char *o = getenv("DS_DISQUE_USA_ORIGINE");
		partage_autre_disque = o && !strcmp(o, "0");
	}
	char n[256]; long l2, l5, lm;
	snprintf(n, sizeof n, "%s/PROGRAM.002", d); uint8_t *p2 = lire(n, &l2);
	snprintf(n, sizeof n, "%s/PROGRAM.005", d); uint8_t *p5 = lire(n, &l5);
	if (!p2 || !p5) { fprintf(stderr, "PROGRAM.002 / 005 introuvables dans %s\n", d); return 1; }
	saturn_hi = calloc(1, 0x100000);
	saturn_lo = calloc(1, 0x100000);
	salle_zone_reserver();
	static uint8_t b[1 << 20];
	fprintf(fr, "Vérificateur des salles (outils/verifier_salles). Colonnes : taille et pic du tampon (Ko) ; faces posées du décor ;\n"
	            "rang max ; superposées décor/décor : séparées / NON séparées (contenues+partielles) ; acteur/décor (contenues+partielles,\n"
	            "acteurs à la place de leur table : le jeu peut les déplacer, ex. type 142 de 011_00) ;\n"
	            "cachées (retirables) ; jonctions en T dans le même plan, entre deux plans ; fentes ; lignes de VRAM salle seule\n"
	            "(sur 1312 ; ! : la salle seule déborde) ; doublon de. Groupes sans fondu après les salles de leur carte.\n\n");
	fprintf(fr, "salle   taille    pic | faces rang | sep  non_sep(c+p) | acteur(c+p) | cachees | T_plan T_2pl fentes | vram_seule | doublon\n");
	fprintf(ft, "Textures de chaque salle (salle_ram.c : décor, modèles des acteurs, images des animations), n° du jeu ; * : réduite ; a : image d'animation seulement\n");
	fprintf(fd, "Détails (positions en unités du jeu, repère du jeu x y z ; e = entrée du décor, a = acteur, q = quad du modèle, t = n° de texture)\n");
	long tot_pixels_cartes = 0, tot_salles = 0, tot_salles_u = 0; int nb = 0, nb_err = 0;
	long tot[10] = {0};
	int vram_max = 0, nb_deborde = 0, nb_planb = 0, nb_partiels = 0; char vram_nom[12] = "";
	long tampon_max = 0; char tampon_nom[12] = "";   // groupe préparé le plus grand dans le tampon
	pk = fopen(chemin_pak, "wb");
	if (!pk) { fprintf(stderr, "%s : écriture impossible\n", chemin_pak); return 1; }
	{
		static PakEnTete pe;
		memcpy(pe.magie, PAK_MAGIE, 4);
		pk_poser(0, &pe, sizeof pe);
		fflush(pk);
	}
	salle_pak_chemin = chemin_pak;   // salle.c lit les salles déjà écrites, comme sur DS
	salle_plan_produire = true;
	const char *seules = getenv("VERIF_CARTES");   // essai : cartes listées seulement (ex. "18,29"), fichiers de salle des autres absents
	for (int carte = 8; carte < 108; carte++) {
		if (seules) {
			char c3[8]; snprintf(c3, sizeof c3, "%d", carte);
			const char *q = seules; bool vu = false;
			while (*q) { size_t k = strcspn(q, ","); if (k == strlen(c3) && !strncmp(q, c3, k)) vu = true; q += k; if (*q) q++; }
			if (!vu) continue;
		}
		snprintf(n, sizeof n, "%s/PROGRAM.%03d", d, carte); uint8_t *m = lire(n, &lm);
		if (!m || lm < 0x5F800) { free(m); continue; }
		tot_pixels_cartes += 0x40000 - 0x800;
		memset(saturn_hi, 0, 0x100000);
		memcpy(saturn_hi + 0xC000, p2, l2); memcpy(saturn_hi + 0x24000, p5, l5);
		memcpy(saturn_hi + 0x60000, m + 0x40000, 0x1F800); memcpy(saturn_hi + 0x7F800, m, 0x800);
		uint32_t A = 0x06060004, w0 = (m[0x40000] << 8) | m[0x40001], w1 = (m[0x40002] << 8) | m[0x40003];
		be32(0x060FE1DC, A); be32(0x060FE1E0, A + 2 * w0); be32(0x060FE1E4, A + 2 * w1);
		int nb_salles = ((m[0x40004] << 8) | m[0x40005]) / 3;
		memset(carte_tex, 0, sizeof carte_tex);
		if (nb_salles > PAK_SALLES_MAX) { fprintf(stderr, "carte %d : %d salles > %d\n", carte, nb_salles, PAK_SALLES_MAX); return 1; }
		pk_bloc = pk_fin;
		pk_c = (PakCarte){ (uint16_t)nb_salles, 0, 0, 0 };
		memset(pk_s, 0, sizeof pk_s);
		pk_fin += sizeof(PakCarte) + sizeof(PakSalle) * (uint32_t)nb_salles;
		pk_carte_maj(carte);
		static uint8_t plan_nb[PAK_SALLES_MAX]; static long plan_taille[PAK_SALLES_MAX];
		memset(plan_nb, 0, sizeof plan_nb);
		for (int s = 0; s < nb_salles; s++) {
			char nom[12]; snprintf(nom, sizeof nom, "%03d_%02d", carte, s);
			uint32_t taille = 0;
			memset(b, 0, sizeof b);
			salle_lues_debut();
			int r = salle_ram_construire(b, SALLE_TAMPON_TAILLE, carte - 8, s, &taille);
			if (r) { fprintf(fr, "%s ÉCHEC %d (tampon de %d Ko)\n", nom, r, SALLE_TAMPON_TAILLE / 1024); nb_err++;
				if (fe) fprintf(fe, "ERREUR %s : pas construite (erreur %d)\n", nom, r);
				continue; }
			nb++;
			mor_tot += salle_ram_morceaux; mor_entiers += salle_ram_groupes_entiers; mor_contour += salle_ram_groupes_contour;
			if (salle_ram_morceaux > mor_max) { mor_max = salle_ram_morceaux; strcpy(mor_nom, nom); }
			{
				int np_ = dsr_ecrire(carte, s, b, taille, &dsr_octets);
				if (np_ < 0) { fprintf(stderr, "%s : plus de %d plages lues\n", nom, PLAGES_MAX); return 1; }
				dsr_nb++;
				if (np_ > dsr_plages_max) { dsr_plages_max = np_; strcpy(dsr_plages_nom, nom); }
				partage_verifier(nom, b, fr);
			}
			const DsvEnTete *et = (const DsvEnTete *)b;
			const DsvQuad *q = (const DsvQuad *)(b + et->off_quads);
			const u32 *dec = (const u32 *)(b + et->off_decor);
			const s16 (*pos)[3] = (const s16 (*)[3])(b + et->off_poses);
			const DsvTexture *tex = (const DsvTexture *)(b + et->off_textures);
			const DsvActeur *ac = (const DsvActeur *)(b + et->off_acteurs);
			const DsvModele *mod = (const DsvModele *)(b + et->off_modeles);
			const uint8_t *sd = (const uint8_t *)(ac + et->nb_acteurs);
			const u16 *num = (const u16 *)(b + ((et->off_poses + 6u * et->nb_poses + 3) & ~3u));   // n° du jeu (off_num)
			const int ech = et->echelle;

			// textures : pixels (fichier), opaques ou non, doublons
			fprintf(ft, "%s", nom);
			static uint8_t vue[512];   // texture d'au moins une face (sinon : image d'une animation)
			memset(vue, 0, sizeof vue);
			for (int i = 0; i < et->nb_quads; i++)
				if (q[i].texture < 512) vue[q[i].texture] = 1;
			for (int i = 0; i < et->nb_textures; i++) {
				fprintf(ft, " %d%s%s", num[i], reduite(carte, s, num[i]) ? "*" : "", vue[i] ? "" : "a");
				if (num[i] < 512) carte_tex[num[i]] = 1;
			}
			fprintf(ft, "\n");
			static int opaque[512];
			uint64_t h = fnv(0xCBF29CE484222325ull, b, taille);
			for (int i = 0; i < et->nb_textures; i++) {
				int t = num[i];
				long off = (long)(((m[4 * t] << 8) | m[4 * t + 1]) & 0xFFFC) * 8 - 0x7800;
				uint32_t oct = tex[i].largeur * tex[i].hauteur / 2;
				opaque[i] = 0;
				if (off < 0x800 || off + oct > 0x40000) { fprintf(fd, "%s texture t%d hors de l'image de la carte\n", nom, t); continue; }
				opaque[i] = 1;
				for (uint32_t k = 0; k < oct && opaque[i]; k++) if (!(m[off + k] & 0xF0) || !(m[off + k] & 0x0F)) opaque[i] = 0;
				int red = reduite(carte, s, t);
				uint64_t ht = fnv(0xCBF29CE484222325ull, m + off, oct);
				ht = fnv(ht, &red, sizeof red);
				ht = fnv(ht, b + et->off_palettes + 32 * tex[i].palette, 32);
				h = fnv(h, &ht, sizeof ht);
				tex_unique(ht, red ? oct / 4 : oct);
			}
			const char *doublon = "-";
			for (int i = 0; i < nsu; i++) if (su[i].h == h && su[i].taille == taille) { doublon = su[i].nom; break; }
			tot_salles += taille;
			if (!strcmp(doublon, "-") && nsu < 1024) { su[nsu].h = h; su[nsu].taille = taille; strcpy(su[nsu++].nom, nom); tot_salles_u += taille; }

			// faces : décor (sans le décalage de rang, rang gardé à part), modèles des acteurs à leur place de départ
			nf = 0;
			int rang_max = 0, n_rang = 0;   // faces opaques de rang > 0 (rendu.c : liste RANGS_MAX)
			for (int i = 0; i < et->nb_decor; i++) {
				const DsvQuad *f = &q[DSV_DECOR_QUAD(dec[i])];
				if (MODE_TRI(f) == 3) continue;   // « fond » : dessinée avant tout
				int32_t o[3] = { pos[DSV_DECOR_POSE(dec[i])][0], pos[DSV_DECOR_POSE(dec[i])][1], pos[DSV_DECOR_POSE(dec[i])][2] };
				int rg = DSV_DECOR_RANG(dec[i]);
				if (rg > rang_max) rang_max = rg;
				if (rg && !(f->drapeaux & QUAD_TRANSP)) n_rang++;
				face_ajouter(f, o, ech, i, -1, rg, opaque[f->texture], num[f->texture]);
			}
			int nf_decor = nf;
			if (n_rang > rangs_max) { rangs_max = n_rang; strcpy(rangs_max_nom, nom); }
			for (int a = 0; a < et->nb_acteurs; a++) {
				if (ac[a].modele == MODELE_AUCUN || (ac[a].drapeaux & ACTEUR_INVISIBLE)) continue;
				const DsvModele *md = &mod[ac[a].modele];
				int32_t o[3] = { ac[a].x << ech, ac[a].y << ech, ac[a].z << ech };
				for (int k = md->debut; k < md->debut + md->nombre; k++) {
					// modèle direct (sommets relus en RAM) : sommets du fichier, position de repos
					face_ajouter(&q[k], o, ech, k, a, md->dessus, opaque[q[k].texture], num[q[k].texture]);
				}
			}

			// superpositions dans le même plan
			long sep = 0, ns_c = 0, ns_p = 0, ac_c = 0, ac_p = 0, cachees = 0;
			for (int i = 0; i < nf; i++)
				for (int j = i + 1; j < nf; j++) {
					Face *f = &fs[i], *g = &fs[j];
					if (f->acteur >= 0 && g->acteur >= 0) continue;
					if (!boites(f, g, TOL_PLAN) || !meme_plan(f, g)) continue;
					double ai = recouvrement(f, g);
					if (ai < AIRE_MIN) continue;
					double petite = f->aire < g->aire ? f->aire : g->aire;
					int contenue = ai >= 0.98 * petite;
					const Face *dessous = f->aire < g->aire ? f : g, *dessus = dessous == f ? g : f;
					double c[3];
					for (int k = 0; k < 3; k++) c[k] = (dessous->mn[k] + dessous->mx[k]) / 2;
					if (f->acteur < 0 && g->acteur < 0) {
						if (f->rang != g->rang) {
							sep++;
							if (contenue && dessus->rang > dessous->rang && dessus->opaque && !dessus->transp) {
								cachees++;
								fprintf(fd, "%s cachee e%d (t%d, rang %d) sous e%d (t%d, rang %d) a (%.0f %.0f %.0f)\n", nom, dessous->ref,
								        dessous->texture, dessous->rang, dessus->ref, dessus->texture, dessus->rang, c[2], c[1], c[0]);
							}
						} else {
							contenue ? ns_c++ : ns_p++;
							const int ca = cause_non_separee(f, g);
							causes[ca]++;
							fprintf(fd, "%s non_separee %s %s e%d (t%d) / e%d (t%d) rang %d, %.1f u2, a (%.0f %.0f %.0f)\n", nom,
							        contenue ? "contenue" : "partielle", CAUSES[ca], f->ref, f->texture, g->ref, g->texture, f->rang, ai,
							        c[2], c[1], c[0]);
						}
					} else {
						const Face *fa = f->acteur >= 0 ? f : g, *fdc = fa == f ? g : f;
						if (fa->rang && !fa->transp) { ac_dessus++; continue; }   // separer_acteurs : dessiné plus près de l'oeil (rendu.c)
						contenue ? ac_c++ : ac_p++;
						fprintf(fd, "%s acteur %s a%d q%d (t%d, type %d) / e%d (t%d), %.1f u2, a (%.0f %.0f %.0f)\n", nom,
						        contenue ? "contenue" : "partielle", fa->acteur, fa->ref, fa->texture, ac[fa->acteur].type, fdc->ref,
						        fdc->texture, ai, c[2], c[1], c[0]);
					}
				}

			// jonctions en T et fentes du décor (sommets triés par x ; un sommet compté une fois par arête)
			static Sommet sv[4 * 8192];
			int ns = 0;
			for (int i = 0; i < nf_decor && ns < 4 * 8192; i++)
				for (int c = 0; c < 4; c++) { memcpy(sv[ns].p, fs[i].v[c], sizeof sv[ns].p); sv[ns++].face = i; }
			qsort(sv, ns, sizeof(Sommet), par_x);
			long nt = 0, nt_autre = 0, nfe = 0;
			for (int i = 0; i < nf_decor; i++)
				for (int c = 0; c < 4; c++) {
					const double *a = fs[i].v[c], *e = fs[i].v[(c + 1) & 3];
					double u[3], l2u = 0;
					for (int k = 0; k < 3; k++) { u[k] = e[k] - a[k]; l2u += u[k] * u[k]; }
					if (l2u < 4 * TOL_FENTE * TOL_FENTE) continue;
					double lu = sqrt(l2u), x0 = fmin(a[0], e[0]) - TOL_FENTE, x1 = fmax(a[0], e[0]) + TOL_FENTE;
					int lo = 0, hi_ = ns;
					while (lo < hi_) { int mi = (lo + hi_) / 2; if (sv[mi].p[0] < x0) lo = mi + 1; else hi_ = mi; }
					double dernier[3] = { 1e30, 1e30, 1e30 };
					for (int k = lo; k < ns && sv[k].p[0] <= x1; k++) {
						if (sv[k].face == i) continue;
						const double *p = sv[k].p;
						if (p[0] == dernier[0] && p[1] == dernier[1] && p[2] == dernier[2]) continue;
						double w[3], t = 0;
						for (int z = 0; z < 3; z++) { w[z] = p[z] - a[z]; t += w[z] * u[z]; }
						t /= l2u;
						if (t * lu <= TOL_FENTE || (1 - t) * lu <= TOL_FENTE) continue;   // près d'un bout : sommet partagé
						double d2 = 0;
						for (int z = 0; z < 3; z++) { double r_ = w[z] - t * u[z]; d2 += r_ * r_; }
						if (d2 >= TOL_FENTE * TOL_FENTE) continue;
						memcpy(dernier, p, sizeof dernier);
						int coin = 0;   // le sommet est-il un coin de la face i (arête repliée) ?
						for (int z = 0; z < 4; z++) if (fs[i].v[z][0] == p[0] && fs[i].v[z][1] == p[1] && fs[i].v[z][2] == p[2]) coin = 1;
						if (coin) continue;
						int plan = meme_plan(&fs[i], &fs[sv[k].face]);   // même surface : la fente se voit à travers
						if (d2 >= TOL_T * TOL_T) nfe++; else if (plan) nt++; else nt_autre++;
						if (d2 < TOL_T * TOL_T && !plan) continue;      // T entre deux plans (bas d'un mur sur un sol) : compté seulement
						fprintf(fd, "%s %s e%d arete %d (t%d) / sommet de e%d (t%d), ecart %.2f, a (%.0f %.0f %.0f)\n", nom,
						        d2 < TOL_T * TOL_T ? "jonction_T" : plan ? "fente" : "fente_2_plans", fs[i].ref, c, fs[i].texture, fs[sv[k].face].ref,
						        fs[sv[k].face].texture, sqrt(d2), p[2], p[1], p[0]);
					}
				}

			// VRAM : salle.c, rangement neuf, salle seule puis son groupe
			int g = -1;
			for (int k = 0; k < 0x32C && g < 0; k++)
				if (saturn_hi[SALLES_JEU_O + 8 * k] == carte - 8 && saturn_hi[SALLES_JEU_O + 8 * k + 1] == s) g = k;
			int l_seule = -1;
			if (g >= 0) {
				salle_seule = true; salle_zone_hauteur(DECOR_LIGNES); salle_zone_neuve();   // sans limite : hauteur d'une salle qui déborde
				if (salle_construire(carte - 8, g)) l_seule = salle_zone_decor_haut();
				salle_seule = false;
			}
			if (l_seule > vram_max) { vram_max = l_seule; strcpy(vram_nom, nom); }
			if (l_seule > DECOR_LIGNES_DS) {
				nb_deborde++;
				fprintf(fr, "AVERTISSEMENT VRAM : salle %s : zone décor %d lignes > %d : réduire des textures de sa carte dans "
				        "reglages/reductions.xml\n", nom, l_seule, DECOR_LIGNES_DS);
				if (fe) fprintf(fe, "ERREUR %s : trop grande pour la VRAM (%d lignes / %d)\n", nom, l_seule, DECOR_LIGNES_DS);
			}
			char vram[32];
			if (g < 0) snprintf(vram, sizeof vram, "hors table");
			else snprintf(vram, sizeof vram, "%9d%s", l_seule, l_seule > DECOR_LIGNES_DS ? "!" : " ");
			fprintf(fr, "%s %6.1f %6.1f | %5d %4d | %4ld %5ld+%-5ld | %5ld+%-5ld | %7ld | %5ld %6ld %5ld | %s | %s\n", nom, taille / 1024.0,
			        salle_ram_pic / 1024.0, et->nb_decor, rang_max, sep, ns_c, ns_p, ac_c, ac_p, cachees, nt, nt_autre, nfe, vram, doublon);
			long v[10] = { sep, ns_c, ns_p, ac_c, ac_p, cachees, nt, nfe, nt_autre, 0 };
			for (int k = 0; k < 9; k++) tot[k] += v[k];
		}
		textures_ecrire(carte, m, lm, carte_tex, red, lred);
		dst_nb++;
		// groupes sans fondu de la carte (toutes ses salles écrites) : préparés comme sur DS depuis chaque salle d'entrée
		// (liens_salles.h, dans le sens du passage), une ligne par salle qui a des voisines
		for (int s = 0; s < nb_salles; s++) {
			int g = -1;
			for (int k = 0; k < 0x32C && g < 0; k++)
				if (saturn_hi[SALLES_JEU_O + 8 * k] == carte - 8 && saturn_hi[SALLES_JEU_O + 8 * k + 1] == s) g = k;
			if (g < 0) continue;
			salle_zone_hauteur(DECOR_LIGNES_DS);   // borne de la DS : groupe refusé puis coupé pour la VRAM comme sur DS
			salle_zone_neuve();
			bool ok = salle_construire(carte - 8, g);
			int voulu = salle_groupe_voulu;
			{   // plan du groupe (salle_fichier.h) : salles gardées, textures réduites
				const u16 *dm;
				const int nd = salle_plan_demi(&dm), np = ok ? salle_nb_preparees() : 1;
				const uint8_t h2[2] = { (uint8_t)np, (uint8_t)nd };
				pk_s[s].plan = pk_fin;
				pk_ecrire(h2, 2);
				pk_ecrire(salle_groupe_liste, 2u * (uint32_t)np);
				pk_ecrire(dm, 2u * (uint32_t)nd);
				plan_nb[s] = (uint8_t)np;
				plan_taille[s] = salle_taille;
			}
			if (voulu < 2) continue;
			char liste[64] = "", nom[12];
			for (int k = 0; k < voulu; k++)
				snprintf(liste + strlen(liste), sizeof liste - strlen(liste), " %02d", saturn_hi[SALLES_JEU_O + 8 * salle_groupe_liste[k] + 1]);
			snprintf(nom, sizeof nom, "%03d_%02d", carte, s);
			int n_groupe = ok ? salle_nb_preparees() : 0;
			const bool c_t = salle_groupe_causes & (1 << SALLE_MEMOIRE), c_v = salle_groupe_causes & (1 << SALLE_VRAM);
			const char *cause = c_t && c_v ? "tampon et VRAM" : c_v ? "VRAM" : c_t ? "tampon" : "échec";
			if (fe && (n_groupe > 1 ? n_groupe : 1) < voulu)
				fprintf(fe, "GROUPE %s %d %d %s\n", nom, n_groupe > 1 ? n_groupe : 1, voulu,
				        c_t && c_v ? "mémoire+VRAM" : c_v ? "VRAM" : c_t ? "mémoire" : "erreur");
			if (n_groupe > 1) {
				if (n_groupe == voulu)
					fprintf(fr, "Groupe %s :%s : préparé", nom, liste);
				else {
					nb_partiels++;
					fprintf(fr, "Groupe en partie %s :%s : %d / %d préparées (%s), les suivantes reconstruites au passage", nom, liste,
					        n_groupe, voulu, cause);
				}
				fprintf(fr, ", tampon %.1f Ko / %d, VRAM %d lignes / %d\n", salle_taille / 1024.0, SALLE_TAMPON_TAILLE / 1024,
				        salle_zone_decor_haut(), DECOR_LIGNES_DS);
				if (salle_taille > tampon_max) { tampon_max = salle_taille; strcpy(tampon_nom, nom); }
			} else {
				nb_planb++;
				fprintf(fr, "Plan B : groupe %s :%s : %s : voisines reconstruites au passage\n", nom, liste, cause);
			}
		}
		pk_carte_maj(carte);
		// relecture des plans comme la DS (salle_pak_plan) : mêmes salles gardées, même tampon, toutes les textures dans le pak
		salle_plan_produire = false;
		for (int s = 0; s < nb_salles; s++) {
			if (!plan_nb[s]) continue;
			int g = -1;
			for (int k = 0; k < 0x32C && g < 0; k++)
				if (saturn_hi[SALLES_JEU_O + 8 * k] == carte - 8 && saturn_hi[SALLES_JEU_O + 8 * k + 1] == s) g = k;
			salle_zone_hauteur(DECOR_LIGNES_DS);
			salle_zone_neuve();
			salle_envois_sans_pixels = 0;
			bool ok = salle_construire(carte - 8, g);
			int np = ok ? salle_nb_preparees() : 1;
			if (np != plan_nb[s] || (ok && salle_taille != plan_taille[s]))
				fprintf(fe, "ERREUR %03d_%02d : plan relu différent (%d salles au lieu de %d)\n", carte, s, np, plan_nb[s]);
			if (salle_envois_sans_pixels)
				fprintf(fe, "ERREUR %03d_%02d : %d textures absentes de salles.pak\n", carte, s, salle_envois_sans_pixels);
		}
		salle_plan_produire = true;
		free(m);
	}
	long tot_tex = 0;
	for (int i = 0; i < ntu; i++) tot_tex += tu[i].octets;
	fprintf(fr, "\nTotal : %d salles (%d en échec), %d sans doublon.\n", nb, nb_err, nsu);
	fprintf(fr, "Superposées décor/décor : séparées %ld, NON séparées %ld contenues + %ld partielles ; acteur/décor %ld + %ld ; cachées %ld.\n",
	        tot[0], tot[1], tot[2], tot[3], tot[4], tot[5]);
	fprintf(fr, "  Faces opaques de rang > 0 : %d au plus (%s).\n", rangs_max, rangs_max_nom);
	fprintf(fr, "  Acteur/décor passés dessus (separer_acteurs) : %ld.\n", ac_dessus);
	fprintf(fr, "  NON séparées par cause :");
	for (int k = 0; k < C_NB; k++) fprintf(fr, " %s %ld%s", CAUSES[k], causes[k], k + 1 < C_NB ? "," : ".\n");
	fprintf(fr, "Jonctions en T dans le même plan %ld (entre deux plans %ld), fentes %ld.\n", tot[6], tot[8], tot[7]);
	fprintf(fr, "VRAM (zone décor, %d lignes) : salle seule la plus haute %s, %d lignes ; salles seules qui débordent %d (!).\n",
	        DECOR_LIGNES_DS, vram_nom, vram_max, nb_deborde);
	fprintf(fr, "Groupes sans fondu : tampon le plus haut %.1f Ko (groupe de %s) sur %d ; groupes en partie %d ; en plan B %d.\n",
	        tampon_max / 1024.0, tampon_nom, SALLE_TAMPON_TAILLE / 1024, nb_partiels, nb_planb);
	fprintf(fr, "ROM visée : salles construites %.1f Mo (sans doublon %.1f Mo) + textures sans doublon %.1f Mo (%d, réductions appliquées)\n"
	            "  contre partie pixels des cartes retirée : %.1f Mo (et nitro:/reductions.bin). Écart : %+.1f Mo.\n",
	        tot_salles / 1048576.0, tot_salles_u / 1048576.0, tot_tex / 1048576.0, ntu, tot_pixels_cartes / 1048576.0,
	        (tot_salles_u + tot_tex - tot_pixels_cartes) / 1048576.0);
	fprintf(fr, "salles.pak : %.1f Mo ; salles %d, %.1f Mo (décor commun rangé une fois : %.2f Mo de moins) ; plages de RAM lues : %d au "
	            "plus (%s), %.2f Mo compactées ; textures : %d cartes, %.1f Mo (pixels identiques entre cartes rangés une fois : %.2f Mo de moins).\n",
	        pk_fin / 1048576.0, dsr_nb, dsr_octets / 1048576.0, pk_partage / 1048576.0, dsr_plages_max, dsr_plages_nom,
	        pk_plages / 1048576.0, dst_nb, pk_textures / 1048576.0, pk_textures_partagees / 1048576.0);
	fprintf(fr, "Faces superposées découpées : %ld morceaux, %d au plus (%s) ; groupes découpés au contour : %ld ; groupes laissés entiers : %ld.\n",
	        mor_tot, mor_max, mor_nom, mor_contour, mor_entiers);
	fprintf(fr, "Décor commun : %d salles ont le décor d'une salle de leur carte (lu une fois dans un groupe) ; vérifiées contre "
	            "la référence %d / %d, écarts %d%s ; empreintes égales au contenu différent %d.\n", decor_communs, partage_vues,
	        PARTAGE_NB, partage_ecarts, partage_autre_disque ? " (autre disque que l'USA d'origine : non vérifiées)"
	        : partage_sans_ref ? " (références absentes)" : "", decor_collisions);
	fclose(fr); fclose(fd); fclose(ft);
	if (fe) fclose(fe);
	fclose(pk);
	if (partage_ecarts) {
		fprintf(stderr, "Décor commun : %d salle(s) différente(s) de la référence (lignes ÉCART de verifier_salles.txt). Changement "
		                "voulu : vider extrait/reference_salles.\n", partage_ecarts);
		return 1;
	}
	printf("extrait/verifier_salles.txt écrit (%d salles)\n", nb);
	return 0;
}
