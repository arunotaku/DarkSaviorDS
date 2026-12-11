// Afficheur VDP2 : RBG0 (plan en rotation de la Saturn : ciel, mer) sur le BG2 de l'écran du haut, sous la 3D (BG0, priorité
// plus haute : sur Saturn le RBG0 est sous le VDP1). Banques VRAM D (tuiles : 1024 par
// paramètre de rotation A/B, une base de caractères chacun), E (cartes) et G (palettes étendues du BG2), canal DMA 2.
// Un BG de la DS n'adresse que 1024 tuiles (64 Ko) : les caractères Saturn utilisés par les cartes sont recopiés dans la fenêtre
// du paramètre (dictionnaire), la VRAM Saturn elle-même reste dans vdp2.c. docs/vdp2.md
// Tout vient de ce que le jeu écrit, relu à chaque image : registres VDP2 (saturn_vdp2_reg), VRAM (vdp2.c),
// CRAM (saturn_vdp2_cram). Paramètres de rotation A/B (RPTA), coefficient par ligne (KTCTL/KTAOF, bit de poids fort = paramètre
// B en RPMD 2 ou ligne transparente), plans (PLSZ, MPOFR, MPxxRA/RB), noms de motifs (PNCR), décalage de couleur (CRAOFB),
// écran arrière (BKTA). Formule : manuel VDP2 (rotation), vérifiée hors DS sur la capture vdp2_*_b (docs/vdp2.md).
// Écran Saturn 352 x 240 étiré sur 256 x 192 comme la 3D (rendu.c) : ligne DS y -> ligne Saturn y * 5 / 4, pixel x -> x * 11 / 8.
// La DS ne fait qu'une transformation affine par BG : les registres du BG2 (carte, matrice, origine) sont rechargés à chaque ligne
// par DMA en HBlank, ce qui reproduit la perspective par ligne (coefficients) et le passage A/B.
// Calcul de couleur du RBG0 en mode rapport avec couleur de ligne ou écran arrière, décalage de couleur du RBG0 et de l'écran
// arrière (palettes()). Non fait : couleur de ligne différente par ligne, mode addition (CCMD), calcul étendu, changement A/B
// par pixel (ΔKAx non nul) ou par fenêtre (RPMD 3), cellules 2x2, 16 couleurs et bitmap, NBG0, NBG2, NBG3.
// NBG1 (plan normal : éclairs du prologue) sur le BG3, voir « NBG1 » plus bas.
// NBG0 (fenêtres du jeu : titrages, barre de vie... composées par fenetres.c) sur le BG1, voir « NBG0 » plus bas.
#include <nds.h>
#include <string.h>
#include "saturn_rt.h"
#include "rendu.h"
#include "vdp2_rendu.h"
#include "carnet.h"
#include "perf.h"
#include "fenetres.h"
#include "titre.h"
#include "palettes.h"

enum { TVMD = 0x00, RAMCTL = 0x0E, BGON = 0x20, CHCTLA = 0x28, CHCTLB = 0x2A, PNCN0 = 0x30, PNCN1 = 0x32, MPABN0 = 0x40,
       SCXIN0 = 0x70, SCYIN0 = 0x74, MPOFN = 0x3C, MPABN1 = 0x44,
       SCXIN1 = 0x80, SCXDN1 = 0x82, SCYIN1 = 0x84, SCYDN1 = 0x86, ZMXIN1 = 0x88, ZMXDN1 = 0x8A, ZMYIN1 = 0x8C, ZMYDN1 = 0x8E,
       CRAOFA = 0xE4, PRISA = 0xF0, PRINA = 0xF8, CCRNA = 0x108, PNCR = 0x38, PLSZ = 0x3A, MPOFR = 0x3E, MPABRA = 0x50,
       MPABRB = 0x60, LCTAU = 0xA8, LCTAL = 0xAA, BKTAU = 0xAC, BKTAL = 0xAE, RPMD = 0xB0, KTCTL = 0xB4, KTAOF = 0xB6,
       RPTAU = 0xBC, RPTAL = 0xBE, CRAOFB = 0xE6, LNCLEN = 0xE8, CCCTL = 0xEC, PRIR = 0xFC, CCRR = 0x10C, CLOFEN = 0x110, CLOFSL = 0x112,
       COAR = 0x114, COBR = 0x11A };
#define VRAM_TOTALE 0x80000u
#define CANAL 2
#define BANQUE_E_TAILLE 0x10000u
#define TUILES_MAX 1024   // tuiles d'une base de caractères (n° sur 10 bits)
// NBG0 : cases du haut de la fenêtre du paramètre A (1023 .. 1024 - N0_CASES), le NBG1 en dessous, le RBG0 depuis le bas.
// Budget DS (non mesuré) : titrage 128 caractères ; un débordement est compté dans vdp2_tuiles_manquantes (ligne 10).
// Écran titre : 512 (menu des sauvegardes : police, cadres, deux couleurs de fenêtre ; pas de RBG0, titre_vblank). À 256, des
// lettres du 3e slot manquaient (trou du test).
// Combat (0x060FDD44 = 5, boucle 0x0600E22C, du début à la fin du combat, pages F0xx et F0FF comprises) : 512 si une inscription
// de combat est réglée en haut (fenetres_combat_en_haut : 2 portraits de 12 x 12 cases, « VS » et barres dépassent 256 tuiles,
// capture DS ; écran de résultat F043 : 385 tuiles distinctes, dump COMBAT RESULTATS, mesure_combat_bas.py), 0 sinon.
static bool combat_mode;
#define N0_CASES (titre_ecran_actif() ? 512 : 256)
// Cases réellement gardées pour le NBG0 : N0_CASES quand une fenêtre est à montrer en haut (titre, titrages, écrans de combat), 0
// sinon. Les fonds 443 (019_02) et 448 ont 1024 caractères différents au paramètre A (mesure_fonds_cars.py : rejeu
// de PROGRAM.440-449 + 40 images du tick ; 443 = dump Ymir VDP2 DEADMAN'S CASTLE) : avec 256 cases gardées en permanence, le reste
// de la carte était transparent (fond coupé en diagonale).
static int n0_reserve = 256;
// Carte du NBG0 (BG1 texte 512 x 512, 8 Ko) en haut de la banque E, sous la carte vide de 2 Ko ; RBG0 et NBG1 en dessous.
#define N0_CARTE (0x10000u - 0x800 - 0x2000)

static u16 *const banque_e = (u16 *)0x06000000;   // VRAM_E en fond principal : cartes 16 bits (base de carte < 64 Ko)
static u16 *const banque_d = (u16 *)0x06020000;   // VRAM_D en fond principal : tuiles 8 bits, paramètre b à + b x 64 Ko
#define BASE_CAR(b) (8 + 4 * (b))                  // base de caractères du BG2CNT (16 Ko) : 0x06020000, 0x06030000

static inline u16 reg(int o) { return saturn_vdp2_reg[o] << 8 | saturn_vdp2_reg[o + 1]; }

// --- Lecture de la VRAM Saturn (0x00000-0x7FFFF, vdp2.c) : octets dans l'ordre Saturn ; NULL : page à 0 ---
static u32 *lues;   // non NULL : pages lues par le calcul en cours (suivi_inchange), notées ici
static const u8 *octets(u32 o) {
	o &= VRAM_TOTALE - 1;
	if (lues)
		lues[o >> 17] |= 1u << ((o >> 12) & 31);
	const u8 *p = vdp2_page(o & ~0xFFFu);
	return p ? p + (o & 0xFFF) : NULL;
}
static u8 octet(u32 o) {
	const u8 *p = octets(o);
	return p ? *p : 0;
}
static u16 mot16(u32 o) { return octet(o) << 8 | octet(o + 1); }
static u32 mot32(u32 o) { return (u32)mot16(o) << 16 | mot16(o + 2); }

// Page modifiée pour l'afficheur : écrite depuis le dernier affichage (vdp2.c) ET contenu différent de la dernière fois qu'il l'a
// vue (empreinte). Le jeu réécrit ses cartes à chaque image en passant par d'autres valeurs (mesure : 80 blocs
// reconvertis sur 32 images en 021_03, captures identiques) : sans l'empreinte, tout était reconverti à chaque image.
#define NB_PAGES_VRAM (VRAM_TOTALE / 0x1000)
static u32 empreintes[NB_PAGES_VRAM];
static u8 verdict[NB_PAGES_VRAM];   // pour l'image en cours : 0 pas encore vu, 1 inchangée, 2 modifiée

static u32 empreinte(u32 i) { return vdp2_page_somme(i); }   // somme tenue à jour par vdp2.c (octet_ecrire) : pas de lecture de la page
static void empreintes_prendre(void) {
	for (u32 i = 0; i < NB_PAGES_VRAM; i++)
		empreintes[i] = empreinte(i);
}
static bool page_sale(u32 o) {
	u32 i = (o & (VRAM_TOTALE - 1)) >> 12;
	if (!(vdp2_pages_sales[i >> 5] >> (i & 31) & 1))
		return false;
	if (!verdict[i]) {
		u32 e = empreinte(i);
		verdict[i] = e != empreintes[i] ? 2 : 1;
		empreintes[i] = e;
	}
	return verdict[i] == 2;
}
// Une page au moins écrite depuis le dernier affichage (sinon les parcours de cartes et de dictionnaires sont inutiles).
static bool vram_ecrite(void) {
	for (u32 i = 0; i < sizeof(vdp2_pages_sales) / sizeof(vdp2_pages_sales[0]); i++)
		if (vdp2_pages_sales[i])
			return true;
	return false;
}
// Une des pages du masque m (une par bit) a vraiment changé : écrite et empreinte différente.
static bool pages_changees(const u32 *m) {
	for (u32 w = 0; w < NB_PAGES_VRAM / 32; w++)
		for (u32 x = m[w] & vdp2_pages_sales[w]; x; x &= x - 1)
			if (page_sale((w * 32 + __builtin_ctz(x)) << 12))
				return true;
	return false;
}

// CRAM changée depuis l'image précédente : drapeau levé par vdp2.c à chaque octet de CRAM qui change (écritures et DMA du jeu),
// lu et remis à faux une fois par image, au début de vdp2_rendu_vblank (remplace une copie de la CRAM de 4 Ko).
static bool cram_changee;
static void cram_comparer(void) {
	cram_changee = vdp2_cram_changee;
	vdp2_cram_changee = false;
}

// Calcul refait seulement si une de ses entrées a changé : registres VDP2, pages VRAM lues la dernière fois, CRAM (si utilisée),
// état DS (etat, n octets, sans octets de remplissage non initialisés). Faux : calcul à refaire, les pages lues seront notées
// (lues) jusqu'à suivi_fin().
#define ETAT_MAX 512
typedef struct {
	bool ok;
	u32 pages[NB_PAGES_VRAM / 32];
	u8 regs[VDP2_REG_TAILLE];
	u8 etat[ETAT_MAX];
} Suivi;
static bool suivi_inchange(Suivi *s, bool cram, const void *etat, u32 n) {
	if (s->ok && !(cram && cram_changee) && !memcmp(s->regs, saturn_vdp2_reg, VDP2_REG_TAILLE) && !memcmp(s->etat, etat, n) &&
	    !pages_changees(s->pages))
		return true;
	memcpy(s->regs, saturn_vdp2_reg, VDP2_REG_TAILLE);
	memcpy(s->etat, etat, n);
	memset(s->pages, 0, sizeof(s->pages));
	s->ok = true;
	lues = s->pages;
	return false;
}
static void suivi_fin(void) { lues = NULL; }

static bool zone_sale(u32 o, u32 n) {
	for (u32 a = o & ~0xFFFu; a < o + n; a += 0x1000)
		if (page_sale(a))
			return true;
	return false;
}

// --- Paramètres de rotation (table de 0x60 octets à RPTA, B à +0x80) ---
typedef struct {
	s32 xst, yst, zst, dxst, dyst, dx, dy, a, b, c, d, e, f, mx, my, kx, ky, dkast, dkax;   // 16.16
	u32 kast;                                                                                // 16.16 non signé
	s32 px, py, pz, cx, cy, cz;                                                              // entiers
} Param;

static s32 signe(u32 w, int bits) { return (s32)(w << (32 - bits)) >> (32 - bits); }
static s32 fixe(u32 o, int bits) { return signe(mot32(o) & ~0x3Fu, bits); }   // bits 5-0 inutilisés
static s32 entier14(u32 o) { return signe(mot16(o), 14); }

// Table de 0x60 octets dans une seule page (cas du jeu : RPTA 0x3FE00) : lue en place, page notée une fois dans lues comme par
// octets() ; sinon (à cheval, ou page à 0) par octet() comme avant. Mêmes valeurs.
static inline u32 be32(const u8 *q) { return (u32)q[0] << 24 | q[1] << 16 | q[2] << 8 | q[3]; }
static inline u16 be16(const u8 *q) { return q[0] << 8 | q[1]; }
static bool param_lire_page(u32 o, Param *p) {
	o &= VRAM_TOTALE - 1;
	if ((o & 0xFFF) > 0x1000 - 0x60)
		return false;
	const u8 *q = octets(o);
	if (!q)
		return false;
#define FX(k, bits) signe(be32(q + (k)) & ~0x3Fu, bits)
#define E14(k) signe(be16(q + (k)), 14)
	p->xst = FX(0x00, 29); p->yst = FX(0x04, 29); p->zst = FX(0x08, 29);
	p->dxst = FX(0x0C, 19); p->dyst = FX(0x10, 19); p->dx = FX(0x14, 19); p->dy = FX(0x18, 19);
	p->a = FX(0x1C, 20); p->b = FX(0x20, 20); p->c = FX(0x24, 20);
	p->d = FX(0x28, 20); p->e = FX(0x2C, 20); p->f = FX(0x30, 20);
	p->px = E14(0x34); p->py = E14(0x36); p->pz = E14(0x38);
	p->cx = E14(0x3C); p->cy = E14(0x3E); p->cz = E14(0x40);
	p->mx = FX(0x44, 30); p->my = FX(0x48, 30);
	p->kx = signe(be32(q + 0x4C), 24); p->ky = signe(be32(q + 0x50), 24);
	p->kast = be32(q + 0x54) & ~0x3Fu; p->dkast = FX(0x58, 26); p->dkax = FX(0x5C, 26);
#undef FX
#undef E14
	return true;
}

static void param_lire(u32 o, Param *p) {
	if (param_lire_page(o, p))
		return;
	p->xst = fixe(o + 0x00, 29); p->yst = fixe(o + 0x04, 29); p->zst = fixe(o + 0x08, 29);
	p->dxst = fixe(o + 0x0C, 19); p->dyst = fixe(o + 0x10, 19); p->dx = fixe(o + 0x14, 19); p->dy = fixe(o + 0x18, 19);
	p->a = fixe(o + 0x1C, 20); p->b = fixe(o + 0x20, 20); p->c = fixe(o + 0x24, 20);
	p->d = fixe(o + 0x28, 20); p->e = fixe(o + 0x2C, 20); p->f = fixe(o + 0x30, 20);
	p->px = entier14(o + 0x34); p->py = entier14(o + 0x36); p->pz = entier14(o + 0x38);
	p->cx = entier14(o + 0x3C); p->cy = entier14(o + 0x3E); p->cz = entier14(o + 0x40);
	p->mx = fixe(o + 0x44, 30); p->my = fixe(o + 0x48, 30);
	p->kx = signe(mot32(o + 0x4C), 24); p->ky = signe(mot32(o + 0x50), 24);
	p->kast = mot32(o + 0x54) & ~0x3Fu; p->dkast = fixe(o + 0x58, 26); p->dkax = fixe(o + 0x5C, 26);
}

// --- Plans : le champ Saturn de 4 x 4 plans, répété (RAOVR 0), devient une carte DS carrée répétée de 512 ou 1024 px ---
typedef struct {
	bool utilise, ok;
	bool repete;        // champ répété (BIT(13) de BG2CNT) ; non : transparent hors de la carte (RxOVR 2)
	u32 adr_plan[16];   // adresse VRAM Saturn de chaque plan (A..P)
	int pw, ph;         // pages par plan
	int w, h, s;        // période du champ en px ; côté de la carte DS
	u32 base;           // décalage de la carte DS dans la banque E
	u16 cnt;            // BG2CNT
} Plan;

static Plan plans[2];
static bool mot1, cnsm;   // noms de motifs sur 1 mot ; mode de numéro de caractère (PNCR)
static int spcn;          // bits de numéro de caractère supplémentaires (PNCR)
static u16 cnt_vide;      // BG2CNT d'une petite carte de zéros : ligne transparente

static u32 octets_page(void) { return mot1 ? 0x2000 : 0x4000; }   // page de 64 x 64 cellules

static void plan_lire(Plan *P, int b) {
	static const u8 pw[4] = {1, 2, 2, 2}, ph[4] = {1, 1, 2, 2};   // PLSZ : 1x1, 2x1, (interdit), 2x2 pages
	u16 plsz = reg(PLSZ) >> (b ? 12 : 8);
	P->pw = pw[plsz & 3];
	P->ph = ph[plsz & 3];
	u32 page = octets_page(), plan = page * P->pw * P->ph;
	int mp = (reg(MPOFR) >> (b ? 4 : 0)) & 7;
	for (int i = 0; i < 16; i++) {
		u16 w = reg((b ? MPABRB : MPABRA) + (i >> 1) * 2);
		u32 n = (i & 1) ? (w >> 8) & 0x3F : w & 0x3F;
		P->adr_plan[i] = (((u32)mp << 6 | n) * page & ~(plan - 1)) & (VRAM_TOTALE - 1);
	}
	int qx = 4, qy = 4;   // plus petite période du champ, en plans
	for (int q = 1; q < 4; q <<= 1) {
		bool okx = qx == 4, oky = qy == 4;
		for (int i = 0; i < 16; i++) {
			okx = okx && P->adr_plan[i] == P->adr_plan[(i & ~3) | ((i & 3) % q)];
			oky = oky && P->adr_plan[i] == P->adr_plan[(((i >> 2) % q) << 2) | (i & 3)];
		}
		if (okx) qx = q;
		if (oky) qy = q;
	}
	P->w = qx * P->pw * 512;
	P->h = qy * P->ph * 512;
	P->s = P->w > P->h ? P->w : P->h;
	P->repete = true;
	// RAOVR / RBOVR (PLSZ bits 11-10 / 15-14) = 2 : transparent hors du champ, pas de répétition. Champ > 1024 px (titre 506 :
	// 4 x 4 plans de 512 px, sol dans le plan A seul, les autres = caractère 0 vide [vérifié : VRAM Ymir VDP2_MAINMENU et export
	// DS]) : la DS montre les 1024 premiers px (plans A, B, E, F) sans répétition ; le reste du champ n'est pas montré.
	if (P->s > 1024 && ((reg(PLSZ) >> (b ? 14 : 10)) & 3) == 2) {
		P->w = P->h = P->s = 1024;
		P->repete = false;
	}
	P->ok = P->s <= 1024;   // plus grande carte en rotation de la DS
}

// Tuiles : numéro de caractère Saturn -> case de tuile DS dans la fenêtre du paramètre b (0 = tuile transparente réservée).
#define DICT 2048   // table de hachage : au plus TUILES_MAX - 1 entrées, à moitié pleine au pire
static u16 dict_car[2][DICT], dict_case[2][DICT];
static int nb_tuiles[2];
static bool trop[2];        // fenêtre pleine : des caractères sont affichés transparents (vdp2_tuiles_manquantes)
int vdp2_tuiles_manquantes;
static int n1_nb;           // caractères du NBG1, posés en haut de la fenêtre du paramètre A (cases 1023, 1022...)
static bool n1_en_b;        // générique : caractères du NBG1 en haut de la fenêtre du paramètre B (n1_case_fusion)
static int plafond(int b) { return TUILES_MAX - 1 - (b ? (n1_en_b ? n1_nb : 0) : n0_reserve + (n1_en_b ? 0 : n1_nb)); }
// Case 0 de la fenêtre A : vide (ligne transparente) auparavant ; la ligne transparente lit maintenant la case 0 de la
// fenêtre B (cnt_vide), jamais attribuée. La case 0 de A prend le 1024e caractère quand rien d'autre n'est gardé (plafond plein).
#define CASE_ZERO 0x8000u   // dict_case : caractère posé en case 0 (0 = place libre du dictionnaire)
static bool case0_prise;
// NBG1 qui a besoin de la case 0 : demandé par les registres et avec au moins un point (n1_est_vide). Lu au moment de la conversion,
// avec les registres du moment : en 019_02, BGON 0x13 et PRINA 0x0607 demandent le NBG1, mais sa carte est vide. Avant,
// n1_voulu = état de la dernière image, d'avant la conversion (charger passe avant n1_maj) : à la 1re entrée, c'était celui de la
// salle précédente, la case 0 était refusée et le 1024e caractère du fond 443 restait transparent (tache à la 1re visite seulement,
// Aru ; conversion de la 2e visite avec l'état de 033_00/019_02).
static bool n1_prend_case0(void);
static u32 dict_pages[2][NB_PAGES_VRAM / 32];   // pages des caractères du dictionnaire (charger : seulement si l'une change)

static void tuile_copier(int b, u32 car, int c) {
	u32 o = (car * 0x20) & (VRAM_TOTALE - 1);
	u16 *d = banque_d + b * 0x8000 + c * 32;
	const u8 *p = (o & 0xFFF) + 64 <= 0x1000 ? octets(o) : NULL;
	if (p || (o & 0xFFF) + 64 <= 0x1000) {   // dans une page (cas normal : caractères 256 couleurs alignés sur 64 octets)
		for (int i = 0; i < 32; i++)
			d[i] = p ? p[2 * i] | p[2 * i + 1] << 8 : 0;
	} else {
		for (int i = 0; i < 32; i++)
			d[i] = octet(o + 2 * i) | octet(o + 2 * i + 1) << 8;
	}
}

static int tuile_case(int b, u32 car) {
	u32 h = (car * 2654435761u) >> 21;
	for (int i = 0; i < DICT; i++, h = (h + 1) & (DICT - 1)) {
		if (!dict_case[b][h]) {
			if (nb_tuiles[b] >= plafond(b)) {
				if (!b && !case0_prise && plafond(0) == TUILES_MAX - 1 && !n1_prend_case0()) {
					case0_prise = true;
					dict_car[b][h] = car;
					dict_case[b][h] = CASE_ZERO;
					u32 pg = ((car * 0x20) & (VRAM_TOTALE - 1)) >> 12;
					dict_pages[b][pg >> 5] |= 1u << (pg & 31);
					tuile_copier(b, car, 0);
					return 0;
				}
				if (!trop[b])
					vdp2_tuiles_manquantes++;
				trop[b] = true;
				return 0;
			}
			dict_car[b][h] = car;
			dict_case[b][h] = ++nb_tuiles[b];
			u32 pg = ((car * 0x20) & (VRAM_TOTALE - 1)) >> 12;   // 64 octets alignés : une page
			dict_pages[b][pg >> 5] |= 1u << (pg & 31);
			tuile_copier(b, car, nb_tuiles[b]);
			return nb_tuiles[b];
		}
		if (dict_car[b][h] == car)
			return dict_case[b][h] & 0x3FF;
	}
	trop[b] = true;
	return 0;
}

static void tuiles_vider(int b) {
	memset(dict_case[b], 0, sizeof(dict_case[b]));
	memset(dict_pages[b], 0, sizeof(dict_pages[b]));
	nb_tuiles[b] = 0;
	trop[b] = false;
	if (!b)
		case0_prise = false;
	for (int i = 0; i < 32; i++)
		banque_d[b * 0x8000 + i] = 0;
}

// Nom de motif Saturn (256 couleurs, cellule 1x1) -> entrée de carte DS en rotation étendue (tuile, miroirs, palette étendue).
static u16 entree(int b, u32 brut) {
	u32 car, pal, hf = 0, vf = 0;
	if (mot1) {
		pal = (brut >> 12) & 7;
		if (cnsm)
			car = (u32)(spcn >> 2) << 12 | (brut & 0xFFF);
		else {
			car = (u32)spcn << 10 | (brut & 0x3FF);
			hf = (brut >> 10) & 1;
			vf = (brut >> 11) & 1;
		}
	} else {
		car = brut & 0x7FFF;
		pal = (brut >> 20) & 7;
		hf = (brut >> 30) & 1;
		vf = brut >> 31;
	}
	return tuile_case(b, car) | hf << 10 | vf << 11 | pal << 12;
}

// Source Saturn du bloc (bx, by) de 512 x 512 px de la carte DS : une page.
static u32 bloc_source(const Plan *P, int bx, int by) {
	int x = (bx * 512) % P->w, y = (by * 512) % P->h;
	int c = x / (P->pw * 512), r = y / (P->ph * 512);
	return P->adr_plan[r * 4 + c] + (((y / 512) % P->ph) * P->pw + (x / 512) % P->pw) * octets_page();
}

// Un nom de motif déjà converti dans ce bloc redonne la même entrée : le dictionnaire ne fait qu'ajouter des caractères (un caractère
// déjà placé garde sa case, un caractère refusé reste refusé : plafond et nb_tuiles ne font que monter), donc rien à rechercher.
// Mémo direct de 64 noms (cartes de mer et de ciel : quelques noms se répètent sur tout le bloc) : évite la sonde du dictionnaire
// (deux tableaux de 4 Ko, accès dispersés hors du cache de données). Mesure hors DS (95 captures, 28,6 M appels avant) : 5,4 M sondes.
static void bloc_convertir(const Plan *P, int b, int bx, int by) {
	u32 src = bloc_source(P, bx, by), tpn = mot1 ? 2 : 4;
	int cote = P->s / 8;
	u16 *d = banque_e + P->base / 2 + by * 64 * cote + bx * 64;
	u32 memo_nom[64];
	u16 memo_val[64];
	bool memo_pris[64] = {false};
	// Rangée de 64 noms identique à une rangée déjà convertie de ce bloc : même sortie (même raison que le mémo : le dictionnaire ne
	// fait qu'ajouter), recopiée. Cartes du fond 441 (D.Valley) : motif de 16 x 16 cellules, 16 rangées différentes sur 64.
	u32 rang_somme[64];
	const u8 *rang_src[64];
	for (int ey = 0; ey < 64; ey++, d += cote) {
		const u8 *p = octets(src + ey * 64 * tpn);   // une ligne de 64 noms (128 ou 256 octets) ne coupe pas une page
		{
			u32 s = 0;
			if (p) {
				typedef u32 __attribute__((may_alias)) mot32_t;
				const mot32_t *w = (const mot32_t *)p;   // ligne alignée sur 128 octets (page + ey x 128 ou 256)
				for (u32 i = 0; i < 16 * tpn; i++)
					s = (s ^ w[i]) * 0x01000193u;
			}
			rang_somme[ey] = s;
			rang_src[ey] = p;
			int k = -1;
			for (int j = 0; j < ey; j++)
				if (rang_somme[j] == s && (rang_src[j] == p || (p && rang_src[j] && !memcmp(rang_src[j], p, 64 * tpn)) ||
				                           (!p && !rang_src[j]))) {
					k = j;
					break;
				}
			if (k >= 0) {
				const u16 *dk = d - (ey - k) * cote;
				for (int ex = 0; ex < 64; ex++)
					d[ex] = dk[ex];
				continue;
			}
		}
		for (int ex = 0; ex < 64; ex++) {
			u32 brut;
			if (!p)
				brut = 0;
			else if (tpn == 2)
				brut = p[ex * 2] << 8 | p[ex * 2 + 1];
			else
				brut = (u32)p[ex * 4] << 24 | p[ex * 4 + 1] << 16 | p[ex * 4 + 2] << 8 | p[ex * 4 + 3];
			u32 m = (brut * 2654435761u) >> 26;
			if (!memo_pris[m] || memo_nom[m] != brut) {
				memo_nom[m] = brut;
				memo_val[m] = entree(b, brut);
				memo_pris[m] = true;
			}
			d[ex] = memo_val[m];
		}
	}
}

static void plan_convertir(const Plan *P, int b) {
	for (int by = 0; by < P->s / 512; by++)
		for (int bx = 0; bx < P->s / 512; bx++)
			bloc_convertir(P, b, bx, by);
}

// Registres du RBG0 qui décident de la disposition : tout recharger s'ils changent. Seulement ceux que lit l'afficheur
// (les registres des NBG, aussi entre 0x28 et 0x6F, changeaient sans rapport avec le RBG0).
static u8 disposition[42];
static bool charge;
static bool n1_place, n1_refaire, n1_actif;   // NBG1 : carte posée dans la banque E, à reconvertir, montré
static u32 n1_base;                            // décalage de la carte du NBG1 dans la banque E

// Plans seuls changés (MPOFR, MPABRx..MPOPRx), format identique (CHCTLB, PNCR, PLSZ, RPMD) : refaire[b] = paramètre dont les plans
// ont changé ; plans[b] relu, sa carte DS garde sa place. Faux : taille ou validité d'une carte changée (banque E à refaire : tout).
// Fond 444 (056_06...) [vérifié : code traduit] : le sous-tick de scène 5 (0x292A08) pose toutes les 8 images les 16 plans du
// paramètre A sur l'une de 4 cartes 0x40000/0x42000/0x44000/0x46000 (0x2A43C0 -> 0x2A42B8 écrit MPABRA..MPOPRA) ; scène 2 (0x292A68)
// pareil. Avant : à chaque changement, tout était reconverti (deux fenêtres de tuiles, NBG1, empreintes des 128 pages).
static bool plans_changes(const u8 *m, bool refaire[2]) {
	Plan nv[2];
	for (int b = 0; b < 2; b++) {
		refaire[b] = plans[b].utilise &&
		             (((m[7] ^ disposition[7]) & (b ? 0x70 : 0x07)) || memcmp(m + 8 + 16 * b, disposition + 8 + 16 * b, 16));
		if (!refaire[b])
			continue;
		nv[b] = plans[b];
		plan_lire(&nv[b], b);
		if (nv[b].ok != plans[b].ok || nv[b].s != plans[b].s)
			return false;
	}
	for (int b = 0; b < 2; b++) {
		if (!refaire[b])
			continue;
		Plan *P = &plans[b];
		u32 base = P->base;
		*P = nv[b];
		P->base = base;
		P->cnt = 1 | BASE_CAR(b) << 2 | (base / 0x800) << 8 | (P->repete ? BIT(13) : 0) | (P->s == 1024 ? 3 : 2) << 14;
	}
	return true;
}

// Paramètres dont les plans ont changé : leur fenêtre de tuiles vidée (les caractères de l'ancienne carte ne servent plus ; 444 :
// 256 caractères différents par carte, 1024 pour les 4, plus que la fenêtre) et leur carte reconvertie. Empreintes reprises
// seulement pour les pages lues par cette conversion (comme empreintes_prendre, qui reprenait les 128 pages).
static void plans_reconvertir(const bool refaire[2]) {
	if (!refaire[0] && !refaire[1])
		return;
	u32 lus[NB_PAGES_VRAM / 32];
	memset(lus, 0, sizeof(lus));
	u32 *avant = lues;
	lues = lus;
	for (int b = 0; b < 2; b++)
		if (refaire[b]) {
			tuiles_vider(b);
			if (plans[b].ok)
				plan_convertir(&plans[b], b);
		}
	lues = avant;
	for (u32 w = 0; w < NB_PAGES_VRAM / 32; w++)
		for (u32 x = lus[w]; x; x &= x - 1) {
			u32 i = w * 32 + __builtin_ctz(x);
			empreintes[i] = empreinte(i);
		}
}

static void charger(void) {
	u8 maintenant[42];
	memcpy(maintenant, saturn_vdp2_reg + CHCTLB, 2);
	memcpy(maintenant + 2, saturn_vdp2_reg + PNCR, 2);
	memcpy(maintenant + 4, saturn_vdp2_reg + PLSZ, 2);
	memcpy(maintenant + 6, saturn_vdp2_reg + MPOFR, 2);
	memcpy(maintenant + 8, saturn_vdp2_reg + MPABRA, 32);   // MPABRA .. MPOPRB
	memcpy(maintenant + 40, saturn_vdp2_reg + RPMD, 2);
	// maintenant : CHCTLB 0-1, PNCR 2-3, PLSZ 4-5, MPOFR 6-7, plans A 8-23, plans B 24-39, RPMD 40-41
	bool tout = !charge || memcmp(maintenant, disposition, 6) || memcmp(maintenant + 40, disposition + 40, 2);
	bool refaire[2] = {false, false};
	if (!tout && memcmp(maintenant, disposition, sizeof(maintenant)))
		tout = !plans_changes(maintenant, refaire);
	if (tout) {
		memcpy(disposition, maintenant, sizeof(maintenant));
		u16 pncr = reg(PNCR);
		mot1 = pncr >> 15;
		cnsm = (pncr >> 14) & 1;
		spcn = pncr & 0x1F;
		int mode = reg(RPMD) & 3;
		plans[0].utilise = mode != 1;
		plans[1].utilise = mode == 1 || mode == 2;
		// cartes depuis le haut de la banque E ; en haut, une carte 128 x 128 px de zéros (ligne transparente)
		u32 haut = BANQUE_E_TAILLE - 0x800;
		for (int i = 0; i < 0x100; i++)
			banque_e[haut / 2 + i] = 0;
		// BG2CNT en rotation étendue : bit 7 à 0 = carte de tuiles 16 bits (bit 7 à 1 = bitmap, GBATEK), cause de l'écran noir
		cnt_vide = 1 | BASE_CAR(1) << 2 | (haut / 0x800) << 8 | BIT(13);   // case 0 de la fenêtre B : vide
		haut = N0_CARTE;   // carte du NBG0 au-dessus des cartes du RBG0 et du NBG1
		for (int b = 0; b < 2; b++) {
			Plan *P = &plans[b];
			if (!P->utilise)
				continue;
			plan_lire(P, b);
			u32 t = (u32)(P->s / 8) * (P->s / 8) * 2;
			if (!P->ok || t > haut) {   // 1024 px x 2 = 64 Ko : le plan B ne tient pas avec la carte vide
				P->ok = false;
				continue;
			}
			haut -= t;
			P->base = haut;
			P->cnt = 1 | BASE_CAR(b) << 2 | (haut / 0x800) << 8 | (P->repete ? BIT(13) : 0) | (P->s == 1024 ? 3 : 2) << 14;
		}
		// carte du NBG1 (64 x 64 entrées, 8 Ko) sous celles du RBG0
		n1_place = haut >= 0x2000;
		n1_base = haut - 0x2000;
		n1_refaire = true;
		for (int b = 0; b < 2; b++) {
			tuiles_vider(b);
			if (plans[b].utilise && plans[b].ok)
				plan_convertir(&plans[b], b);
		}
		empreintes_prendre();
		charge = true;
		return;
	}
	memcpy(disposition, maintenant, sizeof(maintenant));
	// Pages modifiées d'abord, pour les paramètres non refaits : plans_reconvertir reprend ensuite les empreintes des pages qu'il lit
	// (une page de caractères commune aux deux paramètres serait sinon vue inchangée par l'autre).
	for (int b = 0; b < 2 && vram_ecrite(); b++) {   // aucune page écrite depuis le dernier affichage : cartes et caractères inchangés
		const Plan *P = &plans[b];
		if (!P->utilise || !P->ok || refaire[b])
			continue;
		bool change = false;
		for (int by = 0; by < P->s / 512; by++)
			for (int bx = 0; bx < P->s / 512; bx++)
				change |= zone_sale(bloc_source(P, bx, by), octets_page());
		if (change && trop[b]) {
			// fenêtre pleine et carte modifiée : on repart de zéro une fois (libère les caractères qui ne servent plus)
			tuiles_vider(b);
			plan_convertir(P, b);
			continue;
		}
		if (change)
			for (int by = 0; by < P->s / 512; by++)
				for (int bx = 0; bx < P->s / 512; bx++)
					if (zone_sale(bloc_source(P, bx, by), octets_page()))
						bloc_convertir(P, b, bx, by);
		if (pages_changees(dict_pages[b]))   // parcours du dictionnaire seulement si une page de ses caractères a changé
			for (int h = 0; h < DICT; h++)   // caractères modifiés
				if (dict_case[b][h] && zone_sale(dict_car[b][h] * 0x20u, 64))
					tuile_copier(b, dict_car[b][h], dict_case[b][h] & 0x3FF);
	}
	plans_reconvertir(refaire);
}

// Décalage de couleur (CLOFEN, CLOFSL, COAx/COBx) de l'écran dont le bit est donné : valeur signée sur 9 bits ajoutée à chaque
// composante 8 bits, puis bornée à 0..255 (manuel VDP2). Éclairs du prologue : scripts d'effets 0x2A7040 (0x292E98 écrit COA).
static int decal[3];
static bool decal_lire(int bit) {
	if (!(reg(CLOFEN) >> bit & 1))
		return false;
	if (palettes_fondu(NULL)) {   // fondu 0x7F : luminosité des écrans (lum_irq) ; seul le filtre sous l'eau (rouge fixe) reste
		decal[0] = palettes_fondu_rouge();
		decal[1] = decal[2] = 0;
		return decal[0] != 0;
	}
	int o = (reg(CLOFSL) >> bit & 1) ? COBR : COAR;
	bool non_nul = false;
	for (int i = 0; i < 3; i++) {
		decal[i] = signe(reg(o + 2 * i), 9);
		non_nul |= decal[i] != 0;
	}
	return non_nul;
}
static u16 decaler(u16 c) {
	u16 r = 0;
	for (int i = 0; i < 3; i++) {   // R, G, B (bits 0-4, 5-9, 10-14, même ordre sur DS)
		int v = ((c >> (5 * i) & 31) << 3) + decal[i];
		v = v < 0 ? 0 : v > 255 ? 255 : v;
		r |= (v >> 3) << (5 * i);
	}
	return r;
}

// Palettes : 8 palettes de 256 couleurs (bits de palette des noms de motifs + CRAOFB) en palettes étendues du BG2 (slot 2) ;
// couleur 0 de la palette ordinaire = écran arrière (BKTA), visible là où ni la 3D ni le RBG0 ne dessinent.
static u16 cram(u32 c) { return (saturn_vdp2_cram[c * 2] << 8 | saturn_vdp2_cram[c * 2 + 1]) & 0x7FFF; }

// Calcul de couleur en mode rapport (manuel VDP2) : haut x (31 - n) / 32 + dessous x (n + 1) / 32, par composante.

// Mélange puis décalage par composante, calculés une fois pour les 32 valeurs de chaque composante (M7) : mêmes
// formules que le mode rapport ci-dessus et decaler(), qui traitent chaque composante à part ; une couleur = trois lectures de table.
static u16 pal_t[3][32];
static void pal_tables(bool mel, u16 f, u32 n, bool dec) {
	for (int i = 0; i < 3; i++)
		for (int v = 0; v < 32; v++) {
			int x = mel ? (v * (31 - (int)n) + (f >> (5 * i) & 31) * ((int)n + 1)) >> 5 : v;
			if (dec) {
				x = (x << 3) + decal[i];
				x = (x < 0 ? 0 : x > 255 ? 255 : x) >> 3;
			}
			pal_t[i][v] = x << (5 * i);
		}
}
static inline u16 pal_calc(u16 c) { return pal_t[0][c & 31] | pal_t[1][c >> 5 & 31] | pal_t[2][c >> 10 & 31]; }

// Fond de l'écran du bas (BG_PALETTE_SUB[0], noir d'office : dialogue.c) = fond du haut, toujours (demande d'Aru) :
// écran arrière (BKTA) ou couleur de ligne sous le RBG0, décalage de couleur compris (fondus du jeu : blanc au début des combats,
// 0x0600C8D6 CLOFEN 0x7F, dump BLANCDEBUTCOMBAT ; noir des changements de salle). Premier essai : seulement pendant un
// décalage, noir sinon : le bas repassait au noir en une image à la fin du fondu d'entrée de 019_02 / 033_00 (couleur de ligne
// claire), alors que le haut gardait la sienne (test d'Aru).
static u16 fond_bas_calc;
static int fond_bas_pose = -1;
static void fond_bas_poser(void) {
	if (fond_bas_calc != fond_bas_pose) {
		fond_bas_pose = fond_bas_calc;
		BG_PALETTE_SUB[0] = fond_bas_calc;   // palette ordinaire : écrite à tout moment (pas de banque VRAM rendue au processeur)
	}
}

static bool pal_cle_ok;             // palettes() : entrées notées (faux : recalcul)
static u16 posees[16 * 256];        // palettes à poser dans la banque G
static bool posees_ok;
static volatile bool pal_pret;      // posees à recopier au prochain retour vertical
static volatile u16 fond_pose;

// Palettes d'un slot (8 x 256 couleurs de posees depuis dst) : couleur calculée depuis la CRAM, écrite seulement si elle change.
// pal_pret est retiré avant la première couleur changée : l'interruption ne lit jamais posees à moitié refaite ; tant que rien ne
// change, une recopie déjà attendue reste valable (posees intact). `zero` : toutes les couleurs sont celle de la couleur 0 (titre).
// CRAM lue par mots de 16 bits (ordre Saturn gros-boutiste, DS petit-boutiste : octets échangés, bit 15 écarté).
static void pal_remplir(u16 *dst, u32 caos, u32 masque, bool zero, bool *ecrit) {
	const u16 *cr = (const u16 *)saturn_vdp2_cram;
	const bool ok = posees_ok;
	const u16 couleur0 = pal_calc(0);
	for (u32 pal = 0; pal < 8; pal++) {
		const u32 base = ((caos + pal) & 7) << 8;
		u16 *d = dst + pal * 256;
		for (u32 i = 0; i < 256; i++) {
			u32 w = cr[(base | i) & masque];
			u16 v = zero ? couleur0 : pal_calc((w & 0x7F) << 8 | w >> 8);
			if (ok && d[i] == v)
				continue;
			if (!*ecrit) {
				pal_pret = false;
				asm volatile("" ::: "memory");
				*ecrit = true;
			}
			d[i] = v;
		}
	}
}

static void palettes(void) {
	int crmd = (reg(RAMCTL) >> 12) & 3;   // 0 : 1024 couleurs, 1 : 2048 ; 2-3 (24 bits) non gérés
	if (crmd >= 2)
		return;
	u32 masque = crmd ? 0x7FF : 0x3FF, caos = reg(CRAOFB) & 7, caos1 = (reg(CRAOFA) >> 4) & 7;
	// Second écran du calcul de couleur du RBG0 : écran de couleur de ligne inséré sous le RBG0 (LNCLEN R0LCEN, table LCTA : indice
	// de couleur en CRAM), sinon écran arrière (BKTA). Sur DS : couleur de fond. Table par ligne : couleur de la ligne 0 seulement.
	bool ligne = (reg(LNCLEN) & 0x10) && ((reg(BGON) & 0x10) || !credits_actif());   // générique, RBG0 éteint : écran arrière (BKTA) seul sous les étoiles
	u16 fond = mot16(((u32)(reg(BKTAU) & 7) << 16 | reg(BKTAL)) * 2) & 0x7FFF;
	if (ligne)
		fond = cram(mot16(((u32)(reg(LCTAU) & 7) << 16 | reg(LCTAL)) * 2) & masque);
	// Calcul de couleur du RBG0 (CCCTL R0CCEN, mode rapport, ratio CCRR) fait dans ses palettes : le second écran est d'une seule
	// couleur sur DS, le résultat est le même qu'un mélange alpha, et le seul mélange alpha de la DS reste libre pour le NBG1.
	// Entrées du calcul : CRAM (cram_changee), RAMCTL, LCTA/BKTA, CRAOFA/CRAOFB/LNCLEN, CCCTL, CCRR..COBB, fond lu en VRAM,
	// BGON et PRINA (NBG1 demandé ou non : ses palettes ne sont calculées que s'il l'est).
	// Inchangées : palettes et fond déjà posés (fond_pose garde sa valeur). pal_cle_ok remis à faux par allumer().
	static u8 cle_regs[42];
	static u16 cle_fond;
	u8 regs[42];
	memcpy(regs, saturn_vdp2_reg + RAMCTL, 2);
	memcpy(regs + 2, saturn_vdp2_reg + LCTAU, 8);     // LCTAU .. BKTAL
	memcpy(regs + 10, saturn_vdp2_reg + CRAOFA, 6);   // CRAOFA, CRAOFB, LNCLEN
	memcpy(regs + 16, saturn_vdp2_reg + CCCTL, 2);
	memcpy(regs + 18, saturn_vdp2_reg + CCRR, 20);    // CCRR .. COBB (CLOFEN, CLOFSL, COAx, COBx)
	if (palettes_fondu(NULL)) {
		memset(regs + 22, 0, 16);   // CLOFEN .. COBB : le fondu gris est fait par la luminosité, les palettes ne bougent pas
		int r = palettes_fondu_rouge();   // sauf le filtre sous l'eau (rouge fixe)
		regs[22] = (u8)(r >> 8);
		regs[23] = (u8)r;
	}
	memcpy(regs + 38, saturn_vdp2_reg + BGON, 2);
	memcpy(regs + 40, saturn_vdp2_reg + PRINA, 2);
	if (pal_cle_ok && !cram_changee && fond == cle_fond && !memcmp(regs, cle_regs, sizeof(regs)))
		return;
	memcpy(cle_regs, regs, sizeof(regs));
	cle_fond = fond;
	pal_cle_ok = true;
	bool mel = (reg(CCCTL) & 0x110) == 0x10, titre = titre_ecran_actif(), ecrit = false;
	u32 n = reg(CCRR) & 31;
	// La banque G n'est rendue au processeur que si une couleur change, et seulement par l'interruption VBlank (vblank_irq) : en
	// LCD pendant l'affichage, les BG perdent leur palette (barre noire, et : l'afficheur dure jusqu'à 25 ms et
	// finissait après le retour vertical). posees est la seule copie : chaque couleur y est comparée puis posée (pal_remplir).
	// decal_lire pose le décalage lu par decaler : RBG0 (R0COEN) puis NBG1 (N1COEN), dans le même ordre qu'avant.
	bool d = decal_lire(4);   // R0COEN
	pal_tables(mel && !titre, fond, n, d);
	pal_remplir(posees, caos, masque, titre, &ecrit);   // slot 2 : RBG0, 8 palettes (titre : pas de RBG0)
	// NBG1 : seulement s'il est demandé (même test de registres que n1_maj) ; BGON et PRINA sont dans la clé, ses palettes sont
	// donc refaites à l'image où il est demandé, avant n1_maj.
	if ((reg(BGON) & 2) && ((reg(PRINA) >> 8) & 7)) {
		d = decal_lire(1);   // N1COEN
		pal_tables(false, 0, 0, d);
		pal_remplir(posees + 2048, caos1, masque, false, &ecrit);   // slot 3 : NBG1, 8 palettes
	}
	if (ecrit) {
		asm volatile("" ::: "memory");
		posees_ok = pal_pret = true;
	}
	// Décalage du fond : celui du RBG0 sur la couleur de ligne (mélangée au RBG0 avant le décalage), celui de l'écran arrière
	// (BKCOEN) sinon.
	bool decale = ligne ? decal_lire(4) : decal_lire(5);
	if (decale)
		fond = decaler(fond);
	fond_pose = fond;   // BG_PALETTE[0], posé par l'interruption VBlank
	fond_bas_calc = fond;
}

// Priorités : numéro de priorité Saturn le plus haut devant ; à égalité, sprite puis RBG0 puis NBG1 (ordre du manuel VDP2, à
// vérifier). DS : 0 = devant. La 3D (VDP1) prend la priorité de PRISA (S0PRIN) : la DS n'a qu'une couche 3D (limite DS).
// NBG0 entre RBG0 et NBG1 à égalité (même ordre du manuel).
static int prio_3d, prio_r0, prio_n0, prio_n1;
static void priorites(void) {
	int p[4] = {reg(PRISA) & 7, reg(PRIR) & 7, reg(PRINA) & 7, (reg(PRINA) >> 8) & 7}, r[4];
	for (int i = 0; i < 4; i++) {
		r[i] = 0;
		for (int j = 0; j < 4; j++)
			if (p[j] > p[i] || (p[j] == p[i] && j < i))
				r[i]++;
	}
	prio_3d = r[0];
	prio_r0 = r[1];
	prio_n0 = r[2];
	prio_n1 = r[3];
	REG_BG0CNT = (REG_BG0CNT & ~3) | prio_3d;
}

// --- NBG1 (plan normal) sur le BG3 de l'écran du haut, en rotation étendue : carte 512 x 512 px répétée, matrice d'étirement
// 352 x 240 -> 256 x 192 (x 11 / 8, y 5 / 4, comme le RBG0) multipliée par le zoom du NBG1 (ZMXx1/ZMYx1), origine = défilement
// (SCXx1/SCYx1). Caractères 256 couleurs recopiés en haut de la fenêtre de tuiles du paramètre A (le RBG0 la remplit depuis le
// bas, plafond()) ; carte dans la banque E sous les cartes du RBG0 ; palettes étendues slot 3 (palettes()) ; calcul de couleur
// (CCCTL N1CCEN, ratio CCRNA) par le mélange alpha de la DS. Éclairs du prologue : 0x292EC4/0x292F14 copient les motifs dans
// la carte 0x7E000, 0x292C5C/0x292CB4 font varier CCRNA. Limites : 256 couleurs, cellules 1x1, plan d'une page et 4 plans
// identiques (période 512 px). Sans RBG0 : n1_seul_maj (FX du Bilanium, PROGRAM.498).
#define N1_DICT 1024
static u16 n1_dict_car[N1_DICT], n1_dict_case[N1_DICT];
static bool n1_trop, n1_mot1, n1_cnsm;
static int n1_spcn;
static u32 n1_adr;          // page Saturn de la carte
static u8 n1_disposition[12];
static u16 n1_cnt;          // BG3CNT (recopié à chaque ligne par le DMA, avec le BG2CNT)
// Registres du BG3 et du mélange, posés par l'interruption VBlank avec la table de lignes qu'ils accompagnent (bg3[t]) : écrits
// pendant l'affichage, BG3X/BG3Y font repartir le BG3 du haut de son image à la ligne en cours (éclair en double).
typedef struct {
	bool on;
	s16 pa, pd;
	s32 x, y;
	u16 bldcnt, bldalpha;
} Bg3;
static Bg3 bg3_calc, bg3[2];

// Générique (PROGRAM.505) : le ciel (RBG0, 1024 + 566 tuiles) et les étoiles (NBG1, 630 tuiles) sont à l'écran ensemble pendant le fondu
// des étoiles (CCRNA) : 2220 tuiles pour 2 x 1024 de place. Les caractères du NBG1 vont donc en haut de la fenêtre B et les tuiles
// quasi identiques (même palette, chaque composante à 1 niveau sur 31 près : invisible) ne sont gardées qu'une fois (630 -> 242 sur
// la VRAM du générique). Seulement pendant le générique (n1_en_b) ; les autres salles gardent le chemin d'origine.
#define N1_REPS 600
static u16 n1_rep_c[N1_REPS];
static u32 n1_rep_s[N1_REPS];
static u8 n1_rep_pal[N1_REPS];
static int n1_nrep;
static u16 n1_rgb[256];   // couleurs (CRAM) de la palette en cours de comparaison ; 0xFFFF : indice 0, transparent
static int n1_rgb_pal = -1;
static void n1_rgb_lire(int pal) {
	if (pal == n1_rgb_pal)
		return;
	n1_rgb_pal = pal;
	u32 masque = ((reg(RAMCTL) >> 12) & 3) ? 0x7FF : 0x3FF;
	u32 base = (((u32)((reg(CRAOFA) >> 4) & 7) + (u32)pal) & 7) << 8;   // comme palettes() (slot 3 : NBG1)
	for (u32 i = 0; i < 256; i++)
		n1_rgb[i] = i ? cram((base | i) & masque) : 0xFFFF;
}
static u32 n1_somme(const u8 *t) {
	u32 s = 0;
	for (int i = 0; i < 64; i++) {
		u16 p = n1_rgb[t[i]];
		s += p == 0xFFFF ? 4096 : (p & 31) + (p >> 5 & 31) + (p >> 10 & 31);
	}
	return s;
}
static inline int n1_ecart(int a, int b) { return a > b ? a - b : b - a; }
static bool n1_proche(const u8 *x, const u8 *y) {
	for (int i = 0; i < 64; i++) {
		if (x[i] == y[i])
			continue;
		u16 p = n1_rgb[x[i]], q = n1_rgb[y[i]];
		if (p == 0xFFFF || q == 0xFFFF || n1_ecart(p & 31, q & 31) > 1 || n1_ecart(p >> 5 & 31, q >> 5 & 31) > 1 ||
		    n1_ecart(p >> 10 & 31, q >> 10 & 31) > 1)
			return false;
	}
	return true;
}
static int n1_case_fusion(u32 h, u32 car, u32 pal) {
	u8 t[64];
	u32 o = (car * 0x20) & (VRAM_TOTALE - 1);
	for (int i = 0; i < 64; i++)
		t[i] = (u8)octet(o + i);
	n1_rgb_lire((int)pal);
	u32 s = n1_somme(t);
	for (int r = 0; r < n1_nrep; r++) {
		if (n1_rep_pal[r] != pal)
			continue;
		u32 d = s > n1_rep_s[r] ? s - n1_rep_s[r] : n1_rep_s[r] - s;
		if (d > 192 || !n1_proche(t, (const u8 *)(banque_d + 0x8000 + n1_rep_c[r] * 32)))   // 192 = 64 points x 3 composantes x 1 niveau
			continue;
		n1_dict_car[h] = car;
		n1_dict_case[h] = n1_rep_c[r];
		return n1_rep_c[r];
	}
	int c = TUILES_MAX - 1 - n1_nb;
	if (c <= (plans[1].utilise ? nb_tuiles[1] : 0) || n1_nrep >= N1_REPS) {   // fenêtre B pleine
		if (!n1_trop)
			vdp2_tuiles_manquantes++;
		n1_trop = true;
		return 0;
	}
	n1_nb++;
	n1_dict_car[h] = car;
	n1_dict_case[h] = c;
	tuile_copier(1, car, c);
	n1_rep_c[n1_nrep] = c;
	n1_rep_s[n1_nrep] = s;
	n1_rep_pal[n1_nrep++] = (u8)pal;
	return c;
}

static int n1_case(u32 car, u32 pal) {
	u32 h = (car * 2654435761u) >> 22;
	for (int i = 0; i < N1_DICT; i++, h = (h + 1) & (N1_DICT - 1)) {
		if (!n1_dict_case[h]) {
			if (n1_en_b)
				return n1_case_fusion(h, car, pal);
			int c = TUILES_MAX - 1 - n0_reserve - n1_nb;
			if (c <= (plans[0].utilise ? nb_tuiles[0] : 0) || (plans[0].utilise && case0_prise)) {   // fenêtre A pleine
				if (!n1_trop)
					vdp2_tuiles_manquantes++;
				n1_trop = true;
				return 0;
			}
			n1_nb++;
			n1_dict_car[h] = car;
			n1_dict_case[h] = c;
			tuile_copier(0, car, c);
			return c;
		}
		if (n1_dict_car[h] == car)
			return n1_dict_case[h];
	}
	n1_trop = true;
	return 0;
}

static u16 n1_entree(u32 brut) {   // comme entree() avec PNCN1
	u32 car, pal, hf = 0, vf = 0;
	if (n1_mot1) {
		pal = (brut >> 12) & 7;
		if (n1_cnsm)
			car = (u32)(n1_spcn >> 2) << 12 | (brut & 0xFFF);
		else {
			car = (u32)n1_spcn << 10 | (brut & 0x3FF);
			hf = (brut >> 10) & 1;
			vf = (brut >> 11) & 1;
		}
	} else {
		car = brut & 0x7FFF;
		pal = (brut >> 20) & 7;
		hf = (brut >> 30) & 1;
		vf = brut >> 31;
	}
	return n1_case(car, pal) | hf << 10 | vf << 11 | pal << 12;
}

static bool n1_lire(void) {
	u16 chctla = reg(CHCTLA);
	if (((chctla >> 12) & 3) != 1 || (chctla & 0x300))   // 256 couleurs, cellules 1x1, pas de bitmap
		return false;
	if ((reg(PLSZ) >> 2) & 3)                            // plan d'une page
		return false;
	u16 pn = reg(PNCN1);
	n1_mot1 = pn >> 15;
	n1_cnsm = (pn >> 14) & 1;
	n1_spcn = pn & 0x1F;
	u32 page = n1_mot1 ? 0x2000 : 0x4000, adr[4];
	int mp = (reg(MPOFN) >> 4) & 7;
	for (int i = 0; i < 4; i++) {   // plans A, B (MPABN1), C, D (MPCDN1)
		u16 w = reg(MPABN1 + (i >> 1) * 2);
		u32 m = (i & 1) ? (w >> 8) & 0x3F : w & 0x3F;
		adr[i] = (((u32)mp << 6 | m) * page) & (VRAM_TOTALE - 1);
	}
	if (adr[1] != adr[0] || adr[2] != adr[0] || adr[3] != adr[0])   // champ de période 1024 px : non géré
		return false;
	n1_adr = adr[0];
	return true;
}

static void n1_convertir(void) {
	memset(n1_dict_case, 0, sizeof(n1_dict_case));
	n1_nb = 0;
	n1_nrep = 0;
	n1_rgb_pal = -1;
	n1_en_b = credits_actif();
	n1_trop = false;
	u32 tpn = n1_mot1 ? 2 : 4;
	u16 *d = banque_e + n1_base / 2;
	for (int ey = 0; ey < 64; ey++, d += 64) {
		const u8 *p = octets(n1_adr + ey * 64 * tpn);   // une ligne de 64 noms ne coupe pas une page
		for (int ex = 0; ex < 64; ex++) {
			u32 brut = !p ? 0 : tpn == 2 ? (u32)(p[ex * 2] << 8 | p[ex * 2 + 1])
			                             : (u32)p[ex * 4] << 24 | p[ex * 4 + 1] << 16 | p[ex * 4 + 2] << 8 | p[ex * 4 + 3];
			d[ex] = n1_entree(brut);
		}
	}
}

// NBG1 sans aucun point : carte qui ne nomme que des caractères vides. Sur Saturn il ne montre rien ; sur DS il prendrait la tuile 0
// de la fenêtre A pour ses cases (transparente seulement si elle est vide). 019_02 (fond 443) : BGON demande le NBG1, carte vide,
// et le RBG0 a besoin de la case 0 (1024 caractères) [capture L+R+Select d'Aru : 1023 tuiles en A, NBG1 0 tuile].
// Refait seulement si la VRAM ou les registres du NBG1 ont changé.
static bool n1_vide, n1_vide_ok;
static u8 n1_vide_cle[12];
static bool n1_est_vide(void) {
	u8 cle[12];
	memcpy(cle, saturn_vdp2_reg + CHCTLA, 2);
	memcpy(cle + 2, saturn_vdp2_reg + PNCN1, 2);
	memcpy(cle + 4, saturn_vdp2_reg + PLSZ, 2);
	memcpy(cle + 6, saturn_vdp2_reg + MPOFN, 2);
	memcpy(cle + 8, saturn_vdp2_reg + MPABN1, 4);
	if (n1_vide_ok && !vram_ecrite() && !memcmp(cle, n1_vide_cle, sizeof(cle)))
		return n1_vide;
	memcpy(n1_vide_cle, cle, sizeof(cle));
	n1_vide_ok = true;
	n1_vide = true;
	u32 tpn = n1_mot1 ? 2 : 4, dernier = 0xFFFFFFFFu;
	for (int ey = 0; ey < 64 && n1_vide; ey++) {
		const u8 *p = octets(n1_adr + ey * 64 * tpn);
		if (!p)
			continue;
		for (int ex = 0; ex < 64 && n1_vide; ex++) {
			u32 brut = tpn == 2 ? (u32)(p[ex * 2] << 8 | p[ex * 2 + 1])
			                    : (u32)p[ex * 4] << 24 | p[ex * 4 + 1] << 16 | p[ex * 4 + 2] << 8 | p[ex * 4 + 3];
			u32 car = tpn == 4 ? brut & 0x7FFF
			        : n1_cnsm ? (u32)(n1_spcn >> 2) << 12 | (brut & 0xFFF) : (u32)n1_spcn << 10 | (brut & 0x3FF);
			if (car == dernier)
				continue;
			dernier = car;
			u32 o = (car * 0x20) & (VRAM_TOTALE - 1);
			for (int k = 0; k < 64 && n1_vide; k++)   // caractère 256 couleurs : 64 octets
				n1_vide = !octet(o + k);
		}
	}
	return n1_vide;
}

static bool n1_prend_case0(void) {
	return (reg(BGON) & 2) && ((reg(PRINA) >> 8) & 7) && n1_lire() && !n1_est_vide();
}

static void n1_maj(void) {
	bool montrer = (reg(BGON) & 2) && ((reg(PRINA) >> 8) & 7) && n1_place && n1_lire() && !n1_est_vide();
	if (montrer != n1_actif) {
		n1_actif = montrer;
		n1_refaire = true;
		if (montrer && case0_prise) {   // ses cases vides lisent la tuile 0 de la fenêtre A : RBG0 reconverti sans la case 0
			charge = false;
			n1_actif = bg3_calc.on = false;   // montré à l'image suivante, après la reconversion (case 0 refusée : n1_prend_case0)
			return;
		}
	}
	bg3_calc.on = montrer;
	bg3_calc.bldcnt = BLEND_DST_BG2 | BLEND_DST_BACKDROP;   // la 3D (alpha des polygones) se mélange au RBG0 en dessous
	bg3_calc.bldalpha = 0;
	if (!montrer) {
		n1_nb = 0;   // fenêtre A rendue au RBG0
		return;
	}
	u8 d[12];
	memcpy(d, saturn_vdp2_reg + CHCTLA, 2);
	memcpy(d + 2, saturn_vdp2_reg + PNCN1, 2);
	memcpy(d + 4, saturn_vdp2_reg + PLSZ, 2);
	memcpy(d + 6, saturn_vdp2_reg + MPOFN, 2);
	memcpy(d + 8, saturn_vdp2_reg + MPABN1, 4);
	if (memcmp(d, n1_disposition, sizeof(d))) {
		memcpy(n1_disposition, d, sizeof(d));
		n1_refaire = true;
	}
	bool ecrite = vram_ecrite();
	if (!n1_refaire && ecrite && zone_sale(n1_adr, n1_mot1 ? 0x2000 : 0x4000))
		n1_refaire = true;
	for (int h = 0; !n1_refaire && ecrite && h < N1_DICT; h++)   // caractères modifiés
		if (n1_dict_case[h] && zone_sale(n1_dict_car[h] * 0x20u, 64))
			n1_refaire = true;
	if (n1_refaire) {   // carte ou caractères modifiés : tout reconverti (libère les caractères qui ne servent plus)
		n1_convertir();
		n1_refaire = false;
	}
	n1_cnt = prio_n1 | BASE_CAR(n1_en_b ? 1 : 0) << 2 | (n1_base / 0x800) << 8 | BIT(13) | 2 << 14;
	s32 zx = (reg(ZMXIN1) & 7) << 8 | reg(ZMXDN1) >> 8, zy = (reg(ZMYIN1) & 7) << 8 | reg(ZMYDN1) >> 8;
	bg3_calc.pa = zx * 11 / 8;
	bg3_calc.pd = zy * 5 / 4;
	bg3_calc.x = (reg(SCXIN1) & 0x7FF) << 8 | reg(SCXDN1) >> 8;
	bg3_calc.y = (reg(SCYIN1) & 0x7FF) << 8 | reg(SCYDN1) >> 8;
	if ((reg(CCCTL) & 0x102) == 0x02) {   // N1CCEN, mode rapport : NBG1 x (31 - r) / 32 + dessous x (r + 1) / 32, en 16es
		u32 r = (reg(CCRNA) >> 8) & 31;
		bg3_calc.bldcnt = BLEND_ALPHA | BLEND_SRC_BG3 | BLEND_DST_BG0 | BLEND_DST_BG2 | BLEND_DST_BACKDROP;
		bg3_calc.bldalpha = (32 - r) / 2 | ((r + 1) / 2) << 8;
	}
}

// --- NBG0 (plan normal : fenêtres du jeu) sur le BG1 de l'écran du haut, 1 px Saturn = 1 px DS, fenêtre par fenêtre ---
// Le jeu compose toutes ses fenêtres dans une seule carte NBG0 (0x7C000, 64 x 64 noms de 1 mot ; fenetres.c : celles aiguillées
// vers l'écran du bas, comme la fenêtre de texte de dialogue.c, n'y sont pas dessinées). La DS ne montre que les rectangles des
// fenêtres aiguillées vers le haut (fenetres_haut), chacun à sa place Saturn, ramené dans l'écran de 32 x 24 cases s'il en dépasse
// (l'écran Saturn fait 44 x 30 cases) : une case Saturn = une tuile DS, sans étirement (choix d'Aru).
// Caractères 16 couleurs (pixel gauche = demi-octet fort) convertis en tuiles 8 bits avec la palette dans l'indice (palette x 16 +
// point, 0 transparent), comme carnet.c, dans les N0_CASES cases du haut de la fenêtre A ; une tuile par couple (caractère,
// palette), gardée tant que les pages de caractères lues ne changent pas ; retournements par la carte DS. Palette étendue n° 8 du
// slot 3 (BG1CNT bit 13) = les 256 couleurs du NBG0 : CRAM N0CAOS x 256 + (SPLT x 16 + palette) x 16 + point, SPLT = bits 7-5 de
// PNCN0 ; titrage : PNCN0 = 0xC0EC (SPLT 7), palette 8 -> CRAM 0x780 [vérifié : dump Ymir, export DS 19:35].
// Transparence : sur Saturn, CCCTL 0x0433 (N0CCEN) mais SFCCMD 0x03FF (table 0x0600C3A4) : seuls les points dont la couleur a le
// bit 15 sont mélangés (timer : le noir 0x8000). Écran du haut : la DS ne mélange pas, sauf pendant le fondu des fenêtres (fenetres_fondu), au
// ratio CCRNA du jeu, sur tout le calque, si le NBG1 ne prend pas le mélange alpha. Écran du bas : b_palette.
// Limites : noms de motifs sur 1 mot, cellules 1x1, plan d'une page, 4 plans identiques ; défilement (SCXIN0/SCYIN0) et zoom non
// gérés. Caché pendant le carnet (carnet.c montre la même carte sur l'écran du bas) et l'écran titre (saturn_titre_actif).
#define N0_FENETRES 16
#define N0_DICT 1024  // table de hachage (caractère, palette) -> tuile : au plus N0_CASES (512) entrées
static int n0_nb;
static int n0_refus;   // tuiles refusées (cases pleines) pendant la dernière composition
static bool n0_cnsm, n0_actif, n0_refaire;
static int n0_spcn, n0_splt;
static u32 n0_adr;
static u8 n0_disposition[14];
static u32 n0_pages[NB_PAGES_VRAM / 32];   // pages de caractères converties depuis le dernier vidage du cache
static u32 n0_cle[N0_DICT];                // (caractère << 4 | palette) + 1, 0 = libre
static s16 n0_case[N0_DICT];               // case DS de la tuile, -1 = caractère vide (transparent)
static u16 n0_pal[256], n0_pal_posee[256];
static bool n0_pal_ok;
static volatile bool n0_pal_pret;
typedef struct {
	bool on;
	u16 cnt, hofs, vofs, bldcnt, bldalpha;
} Bg1;
static Bg1 bg1_calc;
static volatile Bg1 bg1_pose;

static Suivi suivi_n0, suivi_bas, suivi_lignes;   // n0_maj, n0_bas, lignes_calculer

static bool n0_lire(void) {
	u16 chctla = reg(CHCTLA);
	if (chctla & 0x73)   // N0CHCN 16 couleurs, pas de bitmap, cellules 1x1
		return false;
	if (reg(PLSZ) & 3)   // plan d'une page
		return false;
	u16 pn = reg(PNCN0);
	if (!(pn >> 15))     // noms de motifs sur 1 mot
		return false;
	n0_cnsm = (pn >> 14) & 1;
	n0_spcn = pn & 0x1F;
	n0_splt = (pn >> 5) & 7;
	u32 adr[4];
	int mp = reg(MPOFN) & 7;
	for (int i = 0; i < 4; i++) {   // plans A, B (MPABN0), C, D (MPCDN0)
		u16 w = reg(MPABN0 + (i >> 1) * 2);
		u32 m = (i & 1) ? (w >> 8) & 0x3F : w & 0x3F;
		adr[i] = (((u32)mp << 6 | m) * 0x2000) & (VRAM_TOTALE - 1);
	}
	if (adr[1] != adr[0] || adr[2] != adr[0] || adr[3] != adr[0])
		return false;
	n0_adr = adr[0];
	return true;
}

#if CAPTURE_RAM
void vdp2_rendu_compteurs(int32_t c[8]) {
	c[0] = n0_nb;
	c[1] = n0_reserve;
	c[2] = n1_nb;
	c[3] = nb_tuiles[0];
	c[4] = nb_tuiles[1];
	c[5] = vdp2_tuiles_manquantes;
	c[6] = trop[0] | trop[1] << 1 | n1_trop << 2 | (n0_refus ? 8 : 0);
	c[7] = n0_actif;
}
#endif

// Cases rendues par n0_garder (tuiles d'aucune des cases de la carte en cours), reprises avant d'en prendre une neuve.
static s16 n0_libres[512];
static int n0_nl;
static u16 n0_vu[N0_DICT];   // n° de la dernière composition qui a demandé l'entrée (n0_gen)
static u16 n0_gen;

static void n0_vider(void) {   // cache des tuiles vidé : tout sera reconverti à la demande
	memset(n0_cle, 0, sizeof(n0_cle));
	memset(n0_pages, 0, sizeof(n0_pages));
	n0_nb = 0;
	n0_nl = 0;
}

static void n0_convertir(int c, const u8 *p, u32 pal) {   // caractère Saturn p (32 octets) -> tuile 8 bits de la case c
	u16 *dt = banque_d + c * 32;
	for (int k = 0; k < 32; k++) {   // 2 points par octet Saturn, 2 points par mot DS
		u32 a = p ? p[k] >> 4 : 0, b = p ? p[k] & 15 : 0;
		dt[k] = (a ? pal << 4 | a : 0) | (b ? pal << 4 | b : 0) << 8;
	}
}

// Pages de caractères converties qui ont changé : leurs tuiles sont reconverties SUR PLACE (même case), les autres gardent la leur.
// Avant : tout le cache était vidé et les cases redonnées dans l'ordre de la nouvelle carte ; les tuiles étaient
// réécrites avant la carte, pendant l'affichage, et l'ancienne carte montrait d'autres tuiles (slots du menu du titre mélangés
// au changement de slot : capture d'Aru ; la couleur du slot choisi change la clé (caractère, palette) des cases de 3 slots
// et donc l'ordre). Faux : plus de case libre pour un caractère devenu non vide (le cache sera vidé).
static bool n0_rafraichir(void) {
	u32 sales[NB_PAGES_VRAM / 32] = {0};
	bool une = false;
	for (u32 i = 0; i < NB_PAGES_VRAM; i++)
		if ((n0_pages[i >> 5] >> (i & 31) & 1) && page_sale(i << 12)) {
			sales[i >> 5] |= 1u << (i & 31);
			une = true;
		}
	if (!une)
		return true;
	for (u32 h = 0; h < N0_DICT; h++) {
		if (!n0_cle[h])
			continue;
		u32 car = (n0_cle[h] - 1) >> 4, pal = (n0_cle[h] - 1) & 15;
		u32 o = (car * 0x20) & (VRAM_TOTALE - 1), i = o >> 12;
		if (!(sales[i >> 5] >> (i & 31) & 1))
			continue;
		const u8 *p = octets(o);
		if (n0_case[h] >= 0) {   // vide ou non : même case (une tuile vide est transparente)
			n0_convertir(n0_case[h], p, pal);
			continue;
		}
		bool vide = true;
		for (int k = 0; p && k < 32 && vide; k++)
			vide = !p[k];
		if (vide)
			continue;
		if (n0_nl)
			n0_case[h] = n0_libres[--n0_nl];
		else if (n0_nb < n0_reserve)
			n0_case[h] = TUILES_MAX - 1 - n0_nb++;
		else
			return false;
		n0_convertir(n0_case[h], p, pal);
	}
	return true;
}

// Tuile DS du caractère car (n° Saturn complet) en palette pal (0-15) : case de la fenêtre A, -1 si le caractère est vide, -2 si
// les N0_CASES cases sont prises (case non montrée, comptée dans vdp2_tuiles_manquantes).
static int n0_tuile(u32 car, u32 pal) {
	u32 cle = (car << 4 | pal) + 1, h = (cle * 2654435761u) >> 22;   // 10 bits
	while (n0_cle[h]) {
		if (n0_cle[h] == cle) {
			n0_vu[h] = n0_gen;
			return n0_case[h];
		}
		h = (h + 1) & (N0_DICT - 1);
	}
	u32 o = (car * 0x20) & (VRAM_TOTALE - 1);   // 32 octets alignés : jamais à cheval sur deux pages
	u32 i = o >> 12;
	n0_pages[i >> 5] |= 1u << (i & 31);
	const u8 *p = octets(o);
	bool vide = true;
	if (p)
		for (int k = 0; k < 32 && vide; k++)
			vide = !p[k];
	int c = -1;
	if (!vide) {
		if (n0_nl)
			c = n0_libres[--n0_nl];
		else if (n0_nb < n0_reserve)
			c = TUILES_MAX - 1 - n0_nb++;
		else {
			vdp2_tuiles_manquantes++;
			n0_refus++;
			return -2;   // pas mise en cache : réessayée après n0_garder
		}
		n0_convertir(c, p, pal);
	}
	n0_cle[h] = cle;
	n0_case[h] = c;
	n0_vu[h] = n0_gen;
	return c;
}

// Cases pleines pendant une composition : seules les entrées demandées par cette composition gardent leur case (même tuile, même
// place : la carte affichée reste juste pour elles) ; les autres cases sont rendues (n0_libres). Avant : cache vidé
// et toutes les cases redonnées dans un autre ordre (voir n0_rafraichir).
static u32 n0_place(u32 cle) { return (cle * 2654435761u) >> 22; }   // place de départ dans la table (comme n0_tuile)

// Efface l'entrée i sans copie (audit RAM, docs/ram.md : `cles` et `cases`, 6 Ko, retirés) :
// effacement des tables à sondage linéaire (Knuth, algorithme R) : les entrées suivantes de la même suite reculent dans le trou
// si leur place de départ n'est pas entre le trou et elles ; la recherche de n0_tuile les trouve toutes.
static void n0_effacer(u32 i) {
	u32 j = i;
	for (;;) {
		n0_cle[i] = 0;
		u32 r;
		do {
			j = (j + 1) & (N0_DICT - 1);
			if (!n0_cle[j])
				return;
			r = n0_place(n0_cle[j]);
		} while (i <= j ? (i < r && r <= j) : (i < r || r <= j));
		n0_cle[i] = n0_cle[j];
		n0_case[i] = n0_case[j];
		n0_vu[i] = n0_vu[j];
		i = j;
	}
}

static void n0_garder(void) {
	// parcours depuis une place vide e : une entrée ne recule que vers h ou plus loin (jamais au-delà d'une place vide), donc
	// une entrée déjà vue n'est plus touchée et celle qui recule en h est relue par le while
	u32 e = 0;
	while (e < N0_DICT && n0_cle[e])
		e++;
	for (u32 k = 1; k <= N0_DICT; k++) {
		u32 h = (e + k) & (N0_DICT - 1);
		while (n0_cle[h] && n0_vu[h] != n0_gen) {
			if (n0_case[h] >= 0 && n0_nl < (int)(sizeof(n0_libres) / sizeof(n0_libres[0])))
				n0_libres[n0_nl++] = n0_case[h];
			n0_effacer(h);
		}
	}
}

// Carte DS (32 x 32 cases, 24 lignes montrées) refaite à chaque mise à jour : seules les fenêtres du haut, une case Saturn par case.
// Écran titre : les fenêtres du menu des sauvegardes placées par titre_fenetres (titre_ecran.c), au lieu de fenetres_haut.
// Les 8 lignes cachées (24-31) sont écrites vides : au titre, le BG1 descend de TITRE_DECALAGE_Y px et montre la ligne 31 en haut.
static void n0_composer(const Fenetre_rect *r, int n) {
	static u16 carte[32 * 32];
	memset(carte, 0, sizeof(carte));
	for (int f = 0; f < n; f++) {
		int l = r[f].l < 32 ? r[f].l : 32, h = r[f].h < 24 ? r[f].h : 24;
		int dx = r[f].dx >= 0 ? r[f].dx : r[f].x + l > 32 ? 32 - l : r[f].x;   // place DS donnée, ou Saturn ramenée dans l'écran
		int dy = r[f].dy >= 0 ? r[f].dy : r[f].y + h > 24 ? 24 - h : r[f].y;
		if (dx < 0) dx = 0;
		if (dy < 0) dy = 0;
		if (dx + l > 32) l = 32 - dx;
		if (dy + h > 24) h = 24 - dy;
		for (int y = 0; y < h; y++) {
			u32 sy = (u32)(r[f].y + y) & 63;
			const u8 *p = octets(n0_adr + sy * 128);   // une ligne de 64 noms ne coupe pas une page
			if (!p)
				continue;
			for (int x = 0; x < l; x++) {
				u32 sx = (u32)(r[f].x + x) & 63;
				u16 brut = p[sx * 2] << 8 | p[sx * 2 + 1];
				if (r[f].remplace)
					fenetres_remplacer(r[f].remplace, sx, sy, &brut);   // encoche des barres de vie (fenetres.c)
				u32 car, flip = 0;
				if (n0_cnsm)
					car = (u32)(n0_spcn >> 2) << 12 | (brut & 0xFFF);
				else {
					car = (u32)n0_spcn << 10 | (brut & 0x3FF);
					flip = brut & 0xC00;   // retournements horizontal / vertical : mêmes bits 10 / 11 que la carte DS
				}
				int c = n0_tuile(car, brut >> 12);
				carte[(dy + y) * 32 + dx + x] = c < 0 ? 0 : (u16)(c | flip | 8 << 12);   // palette étendue 8 du slot 3
			}
		}
	}
	u16 *d = banque_e + N0_CARTE / 2;
	for (int i = 0; i < 32 * 32; i++)
		d[i] = carte[i];
}

// Palette du NBG0 : N0CAOS (CRAOFA) x 256 + SPLT x 256 + palette x 16 + point, décalage de couleur N0COEN (après n0_lire).
// b15 (si non nul) : un bit par couleur dont le mot de la CRAM a le bit 15 (calcul de couleur, SFCCMD : écran du bas, b_palette).
static void n0_palette(u16 *pal, u32 *b15) {
	int crmd = (reg(RAMCTL) >> 12) & 3;
	u32 masque = crmd ? 0x7FF : 0x3FF, caos = reg(CRAOFA) & 7;
	bool dec = crmd < 2 && decal_lire(0);
	if (b15)
		memset(b15, 0, 256 / 8);
	for (u32 i = 0; i < 256; i++) {
		u32 ci = ((caos << 8) + ((u32)n0_splt << 8) + i) & masque;
		u16 c = crmd < 2 ? cram(ci) : 0;
		pal[i] = dec ? decaler(c) : c;
		if (b15 && crmd < 2 && (saturn_vdp2_cram[ci * 2] & 0x80))
			b15[i >> 5] |= 1u << (i & 31);
	}
}

static void n0_maj(void) {
	// écran titre : fenêtres du menu des sauvegardes placées par titre_fenetres (titre_ecran.c), 1 px = 1 px (choix d'Aru)
	bool titre = titre_ecran_actif();
	// carnet_systeme_actif : main.c appelle vdp2_rendu_vblank avant carnet_image ; à la 1re image d'un écran du système le carnet
	// n'est pas encore ouvert et la page passait une image en haut (monstres capturés B100) [vérifié : ordre main.c]
	// n0_reserve = 0 : aucune fenêtre en haut, la carte ne nomme que la case 0 de la fenêtre A, qui peut tenir le 1024e caractère du
	// RBG0 (case0_prise) : calque caché, il n'a rien à montrer [écran noir à la 2e entrée en 033_00, capture d'Aru :
	// NBG0 montré, n0_reserve 0, 1023 tuiles en A (la case 0 n'est pas comptée)].
	bool montrer = (reg(BGON) & 1) && (reg(PRINA) & 7) && !carnet_ouvert() && !carnet_systeme_actif() && (!saturn_titre_actif || titre)
	               && (titre || n0_reserve > 0) && n0_lire();
	if (montrer != n0_actif) {
		n0_actif = montrer;
		n0_refaire = true;
	}
	bg1_calc.on = montrer;
	if (!montrer) {
		bg1_calc.bldcnt = bg1_calc.bldalpha = 0;
		suivi_n0.ok = false;
		return;
	}
	// Entrées hors registres, VRAM et CRAM : fenêtres du haut, priorité, fondu, mélange pris par le NBG1
	struct { Fenetre_rect r[N0_FENETRES]; int n, prio; bool fondu, alpha3, titre; } e;
	memset(&e, 0, sizeof(e));
	e.n = titre ? titre_fenetres(e.r, N0_FENETRES) : fenetres_haut(e.r, N0_FENETRES);
	e.prio = prio_n0;
	e.fondu = fenetres_fondu();
	e.alpha3 = bg3_calc.bldcnt & BLEND_ALPHA;
	e.titre = titre;
	_Static_assert(sizeof(e) <= ETAT_MAX, "etat du NBG0");
	if (suivi_inchange(&suivi_n0, true, &e, sizeof(e)))
		return;   // carte, tuiles, palette et bg1_calc de la dernière fois
	bg1_calc.bldcnt = bg1_calc.bldalpha = 0;
	u8 d[14];
	memcpy(d, saturn_vdp2_reg + CHCTLA, 2);
	memcpy(d + 2, saturn_vdp2_reg + PNCN0, 2);
	memcpy(d + 4, saturn_vdp2_reg + PLSZ, 2);
	memcpy(d + 6, saturn_vdp2_reg + MPOFN, 2);
	memcpy(d + 8, saturn_vdp2_reg + MPABN0, 4);
	memcpy(d + 12, saturn_vdp2_reg + RAMCTL, 2);
	if (memcmp(d, n0_disposition, sizeof(d))) {
		memcpy(n0_disposition, d, sizeof(d));
		n0_refaire = true;
	}
	bool vide = n0_refaire || !n0_rafraichir();   // disposition changée, ou plus de case : tout est reconverti
	if (vide) {   // disposition ou caractères modifiés : tuiles reconverties à la demande
		n0_vider();
		n0_refaire = false;
	}
#if PERF
	uint32_t t = cpuGetTiming();
#endif
	if (!++n0_gen) {   // n° de composition repassé à 0 : aucune entrée ne doit sembler demandée
		memset(n0_vu, 0, sizeof(n0_vu));
		n0_gen = 1;
	}
	n0_refus = 0;
	n0_composer(e.r, e.n);
	if (n0_refus && !vide) {   // cases prises par les tuiles d'un écran fermé ou d'une autre couleur de fenêtre : rendues, une fois
		n0_garder();
		n0_refus = 0;
		n0_composer(e.r, e.n);
	}
#if PERF
	perf_n0 += cpuGetTiming() - t;
	perf_n0_nb++;
#endif
	n0_palette(n0_pal, NULL);
	if (!n0_pal_ok || memcmp(n0_pal, n0_pal_posee, sizeof(n0_pal))) {
		n0_pal_pret = false;
		asm volatile("" ::: "memory");
		memcpy(n0_pal_posee, n0_pal, sizeof(n0_pal));
		asm volatile("" ::: "memory");
		n0_pal_ok = n0_pal_pret = true;
	}
	bg1_calc.hofs = 0;
	bg1_calc.vofs = titre ? (u16)-TITRE_DECALAGE_Y : 0;   // menu du titre : tout le BG1 descend (titre.h)
	bg1_calc.cnt = prio_n0 | BASE_CAR(0) << 2 | BIT(7) | (N0_CARTE / 0x800) << 8 | BIT(13);   // texte 256 x 256, 8 bits
	// N0CCEN, mode rapport, fondu des fenêtres en cours, mélange libre
	// écran titre : fenêtres du menu transparentes en permanence (N0CCEN, CCRNA), sur tout le calque [limite : sur Saturn, seuls
	// les points de couleur à bit 15 sont mélangés (SFCCMD), le texte reste opaque]
	if ((reg(CCCTL) & 0x101) == 0x01 && (fenetres_fondu() || titre) && !(bg3_calc.bldcnt & BLEND_ALPHA)) {
		u32 r = reg(CCRNA) & 31;
		bg1_calc.bldcnt = BLEND_ALPHA | BLEND_SRC_BG1 | BLEND_DST_BG0 | BLEND_DST_BG2 | BLEND_DST_BG3 | BLEND_DST_BACKDROP;
		bg1_calc.bldalpha = (32 - r) / 2 | ((r + 1) / 2) << 8;
	}
	suivi_fin();
	for (u32 w = 0; w < NB_PAGES_VRAM / 32; w++)   // caractères en cache (non relus par octets) : leurs pages aussi
		suivi_n0.pages[w] |= n0_pages[w];
}

// --- NBG0 sur l'écran du bas : zones des fenêtres affichées en bas (fenetres_bas : barre de vie, timer), 1 px = 1 px ---
// BG2 du bas en rotation étendue 256 x 256 (matrice identité), tuiles 8 bits (palette x 16 + point, 0 transparent), palette
// étendue 0 du slot 2 (VRAM H) = les 256 couleurs du NBG0 ; une tuile par case non vide, refaite à chaque image (quelques dizaines).
// VRAM du bas (banque C, 128 Ko : rien de libre) : carte en 0xA800 (entre la carte du carnet 0xA000 et celle de la console 0xB000),
// tuiles 0-600 en 0x0000-0x963F = toute la zone des caractères du carnet (carnet.c BG_CAR : case 0 + 600 caractères, réécrits à
// chaque image où il est ouvert) : le carnet et ce fond ne sont jamais montrés ensemble. Carnet ouvert : rien n'est touché (il
// masque tous les fonds) ; à sa fermeture, carnet.c laisse le BG2 éteint (tuiles écrasées) et n0_bas le rallume après avoir tout
// refait. Priorité 0 ; console et fenêtre de texte passées en priorité 1 (leur ordre entre elles ne change pas).
// 601 cases (256 avant), sans VRAM en plus : inscriptions de combat en bas, une tuile par case non vide ; au plus
// 521 cases (écran de résultat F043 407 + HUD 108 + PAUSE 6, dump COMBAT RESULTATS ; portraits F003 : 352, PORTRAITS_DS ;
// mesure_combat_bas.py). Slots de sauvegarde : 168 (OISEAU SLOTS SAVES).
#define B_CARTE 21     // 0xA800
#define B_CASE0 0      // 0x0000
#define B_CASES (0x9640 / 64)
// Zones du bas en même temps, au plus : en combat 2 barres (2 morceaux chacune autour de leur portrait, + 1 encoche) + 2 portraits
// + écran de combat (4 morceaux autour de PAUSE déplacée, ajouter_sans) + PAUSE + timer = 14 (8 avant : portraits).
#define B_ZONES 14
static int b_bg = -1;
static u16 b_pal[256], b_pal_posee[256];
static bool b_pal_ok, b_pal_attente;
// Couleurs du NBG0 du bas avant mélange (b_brute) et leur bit 15 (b_b15), relevées à la dernière composition.
// Saturn : CCCTL N0CCEN, mode rapport ; seules les couleurs à bit 15 sont mélangées (SFCCMD), au ratio CCRNA = niveau WINDOW
// (0x2FB006, OPTION du carnet ; 0x293F14 le fait varier pendant le fondu des titrages). Barre de vie, timer, cadres de combat :
// leur fond = couleur 15, 0x8000 [vérifié : CRAM 0xE00 / 0xE40, dump bilanium_037]. Sur DS, le dessous est le fond de l'écran
// du bas (fond_bas_calc), comme la fenêtre de texte (dialogue.c) et le carnet (carnet_palette).
static u16 b_brute[256];
static u32 b_b15[256 / 32];
static bool b_brute_ok;
// Palette du bas = b_brute, couleurs à bit 15 mélangées au fond du bas ; posée par vdp2_rendu_palette_bas si elle change.
// Appelée à la composition et après chaque calcul du fond du bas (fond ou niveau changés sans nouvelle composition).
static void b_palette(void) {
	if (!b_brute_ok)
		return;
	bool mel = (reg(CCCTL) & 0x101) == 0x01;
	u32 n = reg(CCRNA) & 31;
	u16 f = fond_bas_calc;
	for (int i = 0; i < 256; i++) {
		u16 c = b_brute[i];
		if (mel && (b_b15[i >> 5] >> (i & 31) & 1))
			c = (u16)(((c & 31) * (31 - n) + (f & 31) * (n + 1)) >> 5 | (((c >> 5 & 31) * (31 - n) + (f >> 5 & 31) * (n + 1)) >> 5) << 5 |
			          (((c >> 10 & 31) * (31 - n) + (f >> 10 & 31) * (n + 1)) >> 5) << 10);
		b_pal[i] = c;
	}
	if (!b_pal_ok || memcmp(b_pal, b_pal_posee, sizeof(b_pal))) {
		memcpy(b_pal_posee, b_pal, sizeof(b_pal));
		b_pal_attente = true;
	}
}
// Carte composée en attente de sa palette : une palette changée n'est posée qu'au retour vertical suivant (VRAM H,
// vdp2_rendu_palette_bas) ; la carte écrite tout de suite montrait une image les cases neuves avec l'ancienne palette (logo PAUSE :
// 0x296080 -> 0x29E35C / 0x29E420 écrivent ses couleurs à l'image où il apparaît, transférées en CRAM par 0x2942B8 avec la carte).
// Carte et BG2 posés par vdp2_rendu_carte_bas, juste après la palette. Les tuiles neuves vont dans des cases que la carte affichée
// ne nomme pas : invisibles d'ici là.
static u16 b_carte[32 * 24];
static bool b_carte_attente;

// Cases nommées par la carte du bas en VRAM (b_prises), valable si b_montre : une composition garde la case d'une place dont la
// tuile n'a pas changé et met les tuiles neuves dans des cases que la carte affichée ne nomme pas. Avant : cases
// redonnées de 1 à k dans l'ordre de la liste (écran de combat avant les barres), tuiles réécrites pendant l'affichage (jusqu'à
// 10,6 ms, perf.txt d'Aru) avant la carte : l'ancienne carte montrait les tuiles neuves à d'autres places (morceaux de
// portraits, de K.O., de FIGHT sur les barres, captures d'Aru). Même défaut que le NBG0 du haut (n0_garder).
static u32 b_prises[(B_CASES + 31) / 32];
static bool b_montre;

static void n0_bas(void) {
	if (carnet_ouvert() || titre_ecran_actif()) {   // titre : l'écran secondaire montre DS.png (titre_ecran.c)
		suivi_bas.ok = false;   // le carnet prend l'écran du bas (et nos tuiles) : tout refait à sa fermeture
		b_montre = false;       // BG2 éteint (carnet.c fermer), tuiles écrasées : aucune case à garder
		return;
	}
	if (b_bg < 0) {
		b_bg = bgInitSub(2, BgType_ExRotation, BgSize_ER_256x256, B_CARTE, 0);
		bgSetPriority(b_bg, 0);
		REG_BG2PA_SUB = 1 << 8;
		REG_BG2PB_SUB = 0;
		REG_BG2PC_SUB = 0;
		REG_BG2PD_SUB = 1 << 8;
		REG_BG2X_SUB = 0;
		REG_BG2Y_SUB = 0;
		REG_BG0CNT_SUB = (REG_BG0CNT_SUB & ~3) | 1;
		REG_BG3CNT_SUB = (REG_BG3CNT_SUB & ~3) | 1;
		REG_DISPCNT_SUB |= DISPLAY_BG_EXT_PALETTE;   // BG2 allumé quand les tuiles sont faites (plus bas)
	}
	struct { Fenetre_rect r[B_ZONES]; int n; } e;   // entrées hors registres, VRAM et CRAM : zones du bas
	memset(&e, 0, sizeof(e));
	e.n = n0_lire() ? fenetres_bas(e.r, B_ZONES) : 0;
	_Static_assert(sizeof(e) <= ETAT_MAX, "etat du bas");
	if (suivi_inchange(&suivi_bas, true, &e, sizeof(e)))
		return;   // carte, tuiles et palette de la dernière fois
	u16 *carte = b_carte;
	for (int i = 0; i < 32 * 24; i++)
		carte[i] = B_CASE0;
	const Fenetre_rect *r = e.r;
	int n = e.n;
	u16 *tuiles = (u16 *)BG_TILE_RAM_SUB(0) + B_CASE0 * 32;
	u16 *m = (u16 *)BG_MAP_RAM_SUB(B_CARTE);
	if (!b_montre)
		memset(b_prises, 0, sizeof(b_prises));
	u32 nouv[(B_CASES + 31) / 32] = {1};   // cases nommées par la nouvelle carte ; case 0 : tuile vide
	int libre = 1;                          // prochaine case à essayer pour une tuile neuve
	for (int i = 0; i < 32; i++)
		tuiles[i] = 0;   // tuile vide (la rotation étendue n'en a pas d'office), réécrite : zone partagée avec le carnet
	for (int f = 0; f < n; f++)
		for (int y = 0; y < r[f].h && r[f].dy + y < 24; y++) {
			u32 sy = (u32)(r[f].y + y) & 63;
			const u8 *p = octets(n0_adr + sy * 128);
			if (!p)
				continue;
			for (int x = 0; x < r[f].l && r[f].dx + x < 32; x++) {
				u32 sx = (u32)(r[f].x + x) & 63;
				u16 brut = p[sx * 2] << 8 | p[sx * 2 + 1];
				if (r[f].remplace)
					fenetres_remplacer(r[f].remplace, sx, sy, &brut);   // encoche des barres de vie (fenetres.c)
				u32 car, flip = 0;
				if (n0_cnsm)
					car = (u32)(n0_spcn >> 2) << 12 | (brut & 0xFFF);
				else {
					car = (u32)n0_spcn << 10 | (brut & 0x3FF);
					flip = brut & 0xC00;
				}
				const u8 *s = octets((car * 0x20) & (VRAM_TOTALE - 1));
				bool vide = true;
				for (int i = 0; s && i < 32 && vide; i++)
					vide = !s[i];
				if (vide)
					continue;
				u32 pal = (brut >> 12) << 4;
				u16 t[32];
				for (int i = 0; i < 32; i++) {
					u32 a = s[i] >> 4, b = s[i] & 15;
					t[i] = (a ? pal | a : 0) | (b ? pal | b : 0) << 8;
				}
				int place = (r[f].dy + y) * 32 + r[f].dx + x;
				// case de la carte affichée à cette place : gardée si sa tuile est la même (barres pendant un changement de page)
				int c = b_montre ? (m[place] & 0x3FF) - B_CASE0 : 0;
				bool garder = c > 0 && c < B_CASES && !(nouv[c >> 5] >> (c & 31) & 1);
				for (int i = 0; garder && i < 32; i++)
					garder = tuiles[c * 32 + i] == t[i];
				if (!garder) {
					// case neuve : ni nommée par la carte affichée, ni déjà prise ; sinon (plus de 600 entre les deux cartes) une case
					// de la carte affichée, qui peut se voir à son ancienne place jusqu'à la nouvelle carte
					while (libre < B_CASES && ((nouv[libre >> 5] | b_prises[libre >> 5]) >> (libre & 31) & 1))
						libre++;
					c = libre;
					if (c >= B_CASES)
						for (c = 1; c < B_CASES && (nouv[c >> 5] >> (c & 31) & 1); c++)
							;
					if (c >= B_CASES)
						continue;   // 600 cases nommées par la nouvelle carte
					u16 *d = tuiles + c * 32;
					for (int i = 0; i < 32; i++)
						d[i] = t[i];
				}
				nouv[c >> 5] |= 1u << (c & 31);
				carte[place] = (u16)((B_CASE0 + c) | flip);   // palette étendue 0
			}
		}
	suivi_fin();
	memcpy(b_prises, nouv, sizeof(b_prises));   // carte affichée à la prochaine composition (posée avant elle si en attente)
	b_montre = true;
	if (n) {
		n0_palette(b_brute, b_b15);   // posée par vdp2_rendu_palette_bas au début du prochain retour vertical, seulement si elle change
		b_brute_ok = true;
		b_palette();
	}
	if (b_pal_attente) {   // palette pas encore posée : la carte l'attend (vdp2_rendu_carte_bas)
		b_carte_attente = true;
		return;
	}
	b_carte_attente = false;
	for (int i = 0; i < 32 * 24; i++)
		m[i] = carte[i];
	REG_DISPCNT_SUB |= DISPLAY_BG2_ACTIVE;   // tuiles et carte refaites (éteint à l'ouverture du carnet)
}

// --- Générique : texte (NBG0, 16 couleurs, une page) sur le BG3 de l'écran du bas, bitmap 8 bits de dialogue.c (VRAM C 0x10000, libre :
// pas de dialogue pendant le générique), 1 px = 1 px comme les autres fenêtres du bas, sans réduction : les lignes du texte tiennent dans
// les 256 colonnes du milieu de l'écran Saturn (colonnes 48-303 de 352, relevé sur la carte 0x7C000) et les 192 rangées du milieu des
// 240 (24 rangées coupées en haut et en bas). Anneau de 256 rangées : la rangée source D (défilement absolu) est dans la rangée D & 255
// du bitmap, le défilement est le décalage BG3Y de l'anneau (bord replié, BG3CNT bit 13). Palette : entrées 32-239 de la palette
// ordinaire du bas (0-15 fenêtre de texte, 16-31 console, 240-255 console), couleurs du NBG0 avec décalage N0COEN et rapport CCRNA sur
// le noir du bas.
#define CB_X0 48   // première colonne Saturn montrée
#define CB_Y0 24   // première rangée Saturn montrée
#define CB_BASE ((u16 *)BG_BMP_RAM_SUB(4))
#define CB_PAL0 32
static bool cb_actif, cb_ok;
static int cb_d[256];         // rangée absolue D tenue par chaque rangée de l'anneau (-1 : à faire)
static u32 cb_hr[64];         // empreinte de chaque rangée de la carte (noms et caractères)
static u8 cb_sale[64];        // rangées de la carte changées depuis la dernière image
static u32 cb_pages[NB_PAGES_VRAM / 32];   // pages des caractères lues (changent : tout refait)
static u8 cb_cle[14];
static int cb_scy, cb_abs;    // défilement vu ; rangée source absolue (sans repli)
static u16 cb_pal[208];
// Décalage vertical de l'anneau : posé par l'interruption VBlank (vblank_irq). Écrit pendant l'affichage, BG3Y fait repartir le BG3 du bas de
// son image à la ligne en cours (texte en double, comme l'éclair du NBG1 plus bas).
static volatile bool cb_y_on;
static volatile u32 cb_y_pose;

// Empreinte de la rangée ty de la carte : ses 64 noms et les caractères qu'ils nomment (changés : la rangée est refaite, et elle seule ;
// refaire tout le défilement d'un coup se voyait : haut neuf, bas ancien pendant l'affichage). Relève aussi, par rangée de points,
// si elle a des points non transparents (cb_pts : un bit par rangée de points), pour trouver les lignes de texte (cb_table).
static u8 cb_pts[64];
static u32 cb_hash_map(int ty) {
	u32 *sv = lues;
	lues = NULL;
	const u8 *p = octets(n0_adr + ty * 128);
	lues = sv;
	u32 h = 0;
	cb_pts[ty] = 0;
	for (int cx = 0; p && cx < 64; cx++) {
		u32 brut = p[cx * 2] << 8 | p[cx * 2 + 1];
		u32 car = n0_cnsm ? (u32)(n0_spcn >> 2) << 12 | (brut & 0xFFF) : (u32)n0_spcn << 10 | (brut & 0x3FF);
		h = h * 31 + brut;
		const u8 *q = octets((car * 0x20) & (VRAM_TOTALE - 1));
		if (!q || (brut >> 12) > 12)
			continue;
		const u32 *w = (const u32 *)q;
		for (int k = 0; k < 8; k++)
			h = h * 31 + w[k];
		u32 m = 0;
		for (int k = 0; k < 32; k++)
			if (q[k])
				m |= 1u << (k >> 2);
		if (!n0_cnsm && (brut & 0x800)) {   // retournement vertical : rangées à l'envers
			u32 r = 0;
			for (int k = 0; k < 8; k++)
				r |= (m >> k & 1) << (7 - k);
			m = r;
		}
		cb_pts[ty] |= (u8)m;
	}
	return h;
}

// Colonnes montrées de la rangée de points sr (0-511). Une ligne de texte = les rangées de points avec des points qui se suivent
// (« (Rit's) » sous un nom est une autre ligne). Ligne d'au plus 256 points : montrée telle quelle, colonnes 48-303 de l'écran Saturn
// (centre) ou décalée si elle en sort. Plus large : colonnes retirées sans toucher aux lettres, pour que tout tienne : séries de
// colonnes vides d'abord (les plus longues : espaces de mots, puis entre lettres), puis colonnes qui répètent la précédente (traits
// épais), puis une colonne de points sur n.
static s16 cb_src[256];   // colonne de l'écran Saturn montrée par chaque colonne du bas, -1 : rien
static int cb_src_r0 = -1;
static u32 cb_sig[352];
static void cb_source(u32 sr, u8 *t);

static bool cb_pt(u32 sr) { return cb_pts[(sr >> 3) & 63] >> (sr & 7) & 1; }

static void cb_table(u32 sr) {
	if (!cb_pt(sr)) {
		cb_src_r0 = -1;
		for (int j = 0; j < 256; j++)
			cb_src[j] = -1;
		return;
	}
	u32 r0 = sr, r1 = sr;
	for (int k = 0; k < 60 && cb_pt((r0 - 1) & 511); k++)
		r0 = (r0 - 1) & 511;
	for (int k = 0; k < 60 && cb_pt((r1 + 1) & 511); k++)
		r1 = (r1 + 1) & 511;
	if (cb_src_r0 == (int)r0)
		return;
	cb_src_r0 = (int)r0;
	for (int j = 0; j < 256; j++)
		cb_src[j] = -1;
	u8 occ[352];
	memset(occ, 0, sizeof(occ));
	memset(cb_sig, 0, sizeof(cb_sig));
	u32 scx = reg(SCXIN0) & 511;
	for (u32 r = r0;; r = (r + 1) & 511) {
		u8 t[512];
		cb_source(r, t);
		for (u32 x = 0; x < 352; x++) {
			u8 v = t[(scx + x) & 511];
			occ[x] |= v != 0;
			cb_sig[x] = cb_sig[x] * 31 + v;
		}
		if (r == r1)
			break;
	}
	int x0 = 0, x1 = 351;
	while (x0 < 352 && !occ[x0])
		x0++;
	while (x1 >= 0 && !occ[x1])
		x1--;
	if (x0 > x1)
		return;
	int w = x1 - x0 + 1;
	if (w <= 256) {
		int d = CB_X0;
		d = d > x0 ? x0 : d;
		d = x1 - d > 255 ? x1 - 255 : d;
		for (int j = 0; j < 256 && d + j < 352; j++)
			cb_src[j] = (s16)(d + j);
		return;
	}
	int len[176], deb[176], nr = 0;   // séries de colonnes vides entre x0 et x1
	for (int x = x0; x <= x1;) {
		if (occ[x]) {
			x++;
			continue;
		}
		int y = x;
		while (!occ[y])
			y++;
		deb[nr] = x;
		len[nr++] = y - x;
		x = y;
	}
	u8 del[352];
	memset(del, 0, sizeof(del));
	int ex = w - 256;
	while (ex > 0) {   // séries vides, la plus longue d'abord, une colonne de moins à la fois (une au moins reste)
		int m = -1;
		for (int i = 0; i < nr; i++)
			if (len[i] > 1 && (m < 0 || len[i] > len[m]))
				m = i;
		if (m < 0)
			break;
		del[deb[m] + --len[m]] = 1;
		ex--;
	}
	for (int x = x0 + 1; ex > 0 && x <= x1; x++)   // colonne identique à la précédente (trait épais)
		if (occ[x] && occ[x - 1] && !del[x - 1] && cb_sig[x] == cb_sig[x - 1]) {
			del[x] = 1;
			ex--;
		}
	if (ex > 0) {   // reste : une colonne de points sur n, répartie
		int nn = 0, acc = 0, ex0 = ex;
		for (int x = x0 + 1; x <= x1; x++)
			nn += occ[x] && !del[x] && !del[x - 1];
		for (int x = x0 + 1; x <= x1 && ex > 0; x++)
			if (occ[x] && !del[x] && !del[x - 1]) {
				acc += ex0;
				if (acc >= nn) {
					acc -= nn;
					del[x] = 1;
					ex--;
				}
			}
	}
	int n = 0;
	s16 col[352];
	for (int x = x0; x <= x1; x++)
		if (!del[x])
			col[n++] = (s16)x;
	int dep = n < 256 ? (256 - n) / 2 : 0;
	for (int j = 0; j < 256 && j < n && j + dep < 256; j++)
		cb_src[j + dep] = col[j];
}

static void cb_source(u32 sr, u8 *t) {   // rangée source sr (0-511) : indices de la palette du bas, 0 transparent
	u32 *sv = lues;
	lues = NULL;
	const u8 *p = octets(n0_adr + (sr >> 3) * 128);
	lues = sv;
	if (!p) {
		memset(t, 0, 512);
		return;
	}
	u32 r = sr & 7;
	for (int cx = 0; cx < 64; cx++) {
		u32 brut = p[cx * 2] << 8 | p[cx * 2 + 1];
		u32 car = n0_cnsm ? (u32)(n0_spcn >> 2) << 12 | (brut & 0xFFF) : (u32)n0_spcn << 10 | (brut & 0x3FF);
		u32 fl = n0_cnsm ? 0 : brut & 0xC00;   // bit 11 : retournement vertical, bit 10 : horizontal
		u32 pal = brut >> 12;
		u8 *d = t + cx * 8;
		const u8 *s = octets((car * 0x20) & (VRAM_TOTALE - 1));
		if (!s || pal > 12) {   // palettes 13-15 : entrées de la console, non gérées
			memset(d, 0, 8);
			continue;
		}
		const u8 *q = s + ((fl & 0x800) ? 7 - r : r) * 4;
		for (int k = 0; k < 8; k++) {
			u32 j = (fl & 0x400) ? 7 - k : k;
			u8 c = (j & 1) ? q[j >> 1] & 15 : q[j >> 1] >> 4;
			d[k] = c ? (u8)(CB_PAL0 + pal * 16 + c) : 0;
		}
	}
}

static void cb_rangee(int D) {
	u8 t[512], out[256];
	u32 sr = (u32)D & 511, scx = reg(SCXIN0) & 511;
	cb_table(sr);
	cb_source(sr, t);
	for (u32 x = 0; x < 256; x++)
		out[x] = cb_src[x] < 0 ? 0 : t[(scx + (u32)cb_src[x]) & 511];
	u16 *g = CB_BASE + (D & 255) * 128;
	for (int i = 0; i < 128; i++)
		g[i] = out[2 * i] | out[2 * i + 1] << 8;
	cb_d[D & 255] = D;
}

static void cb_palette(void) {
	int crmd = (reg(RAMCTL) >> 12) & 3;
	if (crmd >= 2)
		return;
	u32 masque = crmd ? 0x7FF : 0x3FF, caos = reg(CRAOFA) & 7;
	bool dec = decal_lire(0);   // N0COEN
	bool mel = (reg(CCCTL) & 0x101) == 0x01;   // N0CCEN, mode rapport : points à bit 15 de la CRAM mélangés au noir du bas
	int n = reg(CCRNA) & 31;
	for (u32 i = 0; i < 208; i++) {
		u32 ci = ((caos << 8) + ((u32)n0_splt << 8) + i) & masque;
		u16 c = cram(ci);
		bool bit15 = saturn_vdp2_cram[ci * 2] & 0x80;
		if (dec)
			c = decaler(c);
		if (mel && bit15)
			c = (c & 31) * (31 - n) >> 5 | ((c >> 5 & 31) * (31 - n) >> 5) << 5 | ((c >> 10 & 31) * (31 - n) >> 5) << 10;
		if (c != cb_pal[i])
			BG_PALETTE_SUB[CB_PAL0 + i] = cb_pal[i] = c;
	}
}

static void cb_maj(void) {
	bool voulu = credits_actif() && (reg(BGON) & 1) && (reg(PRINA) & 7) && n0_lire();
	if (!voulu) {
		if (cb_actif) {   // fin du générique ou texte éteint : bitmap vidé, BG3 comme avant
			dmaFillWords(0, (void *)CB_BASE, 256 * 256);
			REG_BG3CNT_SUB &= ~BIT(13);
			cb_y_on = false;
			REG_BG3X_SUB = REG_BG3Y_SUB = 0;
			cb_actif = cb_ok = false;
		}
		return;
	}
	if (!cb_actif) {
		cb_actif = true;
		cb_ok = false;
		REG_BG3CNT_SUB |= BIT(13);
		REG_BG3PA_SUB = REG_BG3PD_SUB = 1 << 8;
		REG_BG3PB_SUB = REG_BG3PC_SUB = 0;
	}
	u8 cle[14];
	memcpy(cle, saturn_vdp2_reg + CHCTLA, 2);
	memcpy(cle + 2, saturn_vdp2_reg + PNCN0, 2);
	memcpy(cle + 4, saturn_vdp2_reg + PLSZ, 2);
	memcpy(cle + 6, saturn_vdp2_reg + MPOFN, 2);
	memcpy(cle + 8, saturn_vdp2_reg + MPABN0, 4);
	memcpy(cle + 12, saturn_vdp2_reg + SCXIN0, 2);
	int scy = reg(SCYIN0) & 511;
	bool plein = false, change = false;
	if (!cb_ok || memcmp(cle, cb_cle, sizeof(cle))) {   // disposition changée : tout refait
		memcpy(cb_cle, cle, sizeof(cle));
		memset(cb_pages, 0, sizeof(cb_pages));
		for (int i = 0; i < 256; i++)
			cb_d[i] = -1;
		if (!cb_ok) {
			cb_abs = scy + 2 * 512;
			cb_scy = scy;
			memset(cb_pal, 0xFF, sizeof(cb_pal));   // palette à poser en entier
		}
		cb_ok = plein = true;
	} else
		change = zone_sale(n0_adr, 0x2000) || pages_changees(cb_pages);   // noms ou caractères réécrits
	int dl = (scy - cb_scy) & 511;
	cb_abs += dl < 256 ? dl : dl - 512;
	cb_scy = scy;
	int D0 = cb_abs + CB_Y0;
	lues = cb_pages;
	if (plein || change)
		for (int ty = 0; ty < 64; ty++) {
			u32 h = cb_hash_map(ty);
			if (plein || h != cb_hr[ty]) {
				for (int k = -1; k <= 1; k++)   // la ligne de texte voisine peut changer de colonnes
					cb_sale[(ty + k) & 63] |= !plein;
				cb_src_r0 = -1;
			}
			cb_hr[ty] = h;
		}
	for (int y = 0; y < 192; y++) {
		int D = D0 + y, sl = D & 255;
		if (cb_d[sl] != D || cb_sale[(D & 511) >> 3])
			cb_rangee(D);
	}
	lues = NULL;
	memset(cb_sale, 0, sizeof(cb_sale));
	cb_palette();
	cb_y_pose = (u32)(D0 & 255) << 8;
	cb_y_on = true;
}

static int cb_noir;   // fond du bas du générique : noir tenu quand le fondu du ciel l'a atteint (COAG vers -64), pour que le texte soit sur noir
static u16 cb_fond(u16 f) {
	if (!credits_actif()) {
		cb_noir = 0;
		return f;
	}
	int k = -signe(reg(COAR + 2), 9);
	cb_noir = k > cb_noir ? (k > 64 ? 64 : k) : cb_noir;
	u32 m = 64 - cb_noir;
	return (f & 31) * m >> 6 | ((f >> 5 & 31) * m >> 6) << 5 | ((f >> 10 & 31) * m >> 6) << 10;
}

// Palette du NBG0 du bas (VRAM H rendue au processeur le temps de l'écrire : l'écran du bas n'a plus de palette étendue). Appelé
// en tout premier après swiWaitForVBlank, avec carnet_palette (règle : docs/affichage_ds.md §2). Une image de retard sur les tuiles.
void vdp2_rendu_palette_bas(void) {
	if (!b_pal_attente || carnet_ouvert())
		return;
	vramSetBankH(VRAM_H_LCD);
	for (int i = 0; i < 256; i++)
		VRAM_H_EXT_PALETTE[2][0][i] = b_pal_posee[i];
	vramSetBankH(VRAM_H_SUB_BG_EXT_PALETTE);
	b_pal_attente = false;
	b_pal_ok = true;
}

// Carte du NBG0 du bas en attente de sa palette (b_carte_attente) : posée au même retour vertical que la palette, après
// carnet_palette (main.c). Carnet ouvert : rien (BG2 éteint, tout est refait à sa fermeture).
void vdp2_rendu_carte_bas(void) {
	if (!b_carte_attente)
		return;
	b_carte_attente = false;
	if (carnet_ouvert() || b_pal_attente)
		return;
	u16 *m = (u16 *)BG_MAP_RAM_SUB(B_CARTE);
	for (int i = 0; i < 32 * 24; i++)
		m[i] = b_carte[i];
	REG_DISPCNT_SUB |= DISPLAY_BG2_ACTIVE;
}

// Montré à partir du prochain retour vertical (vblank_irq).
static void n0_publier(void) {
	bg1_pose.on = bg1_calc.on;
	bg1_pose.cnt = bg1_calc.cnt;
	bg1_pose.hofs = bg1_calc.hofs;
	bg1_pose.vofs = bg1_calc.vofs;
	bg1_pose.bldcnt = bg1_calc.bldcnt;
	bg1_pose.bldalpha = bg1_calc.bldalpha;
}

// Registres du BG2 pour une ligne, dans l'ordre de 0x0400000C (BG2CNT .. BG2Y) : 9 mots copiés par DMA en HBlank.
typedef struct {
	u16 cnt2, cnt3, ofs[8];
	s16 pa, pb, pc, pd;
	s32 x, y;
} Ligne;
// Deux tables : le jeu calcule l'une pendant que l'interruption VBlank arme le DMA sur l'autre. 193e ligne : lue au HBlank de la
// ligne 191, invisible (le DMA en HBlank est suspendu pendant le retour vertical).
static Ligne tables[2][193] __attribute__((aligned(32)));
static Ligne *lignes = tables[0];
static volatile int table_montree = -1;   // table que l'interruption VBlank arme, -1 : RBG0 éteint

#define MUL(a, b) ((s64)(a) * (b) >> 16)

static s16 pas_ds(s64 v) {   // 16.16 Saturn par pixel Saturn -> 8.8 par pixel DS (x 352 / 256)
	v = (v * 11 / 8) >> 8;
	return v > 32767 ? 32767 : v < -32768 ? -32768 : (s16)v;
}
static s32 origine_ds(s64 v, const Plan *P) {   // 16.16, ramené dans la carte répétée -> 20.8
	if (!P->repete)   // pas de répétition : origine telle quelle, la DS rend transparent hors de la carte
		return (s32)(v >> 8);
	// s = 512 ou 1024 (plan_lire) : puissance de 2, le masque donne le même reste positif que % puis + t (sans division 64 bits)
	return (s32)((v & (((s64)P->s << 16) - 1)) >> 8);
}

// Coefficient de ligne (table KTCTL / KTAOF) : mêmes lectures que coefficient(), registres relus une fois par image, page de la table
// retrouvée une fois tant que les lignes restent dans la même (la page est notée dans `lues` à la première lecture).
typedef struct {
	u16 kt[2];                  // KTCTL de chaque paramètre (bits 0-1 : table, mot unique)
	u32 ofs[2];                 // KTAOF de chaque paramètre
	u32 page;                   // adresse Saturn de la page en cache, ~0 : aucune
	const u8 *ptr;              // sa mémoire (NULL : page à 0)
} Coef;

static inline __attribute__((always_inline)) bool coefficient_ligne(Coef *c, const Param *p, int v, int b, s32 *k, bool *msb) {
	u16 kt = c->kt[b];
	if (!(kt & 1))
		return false;
	u32 idx = ((p->kast + (u32)p->dkast * (u32)v) >> 16) & 0xFFFF;   // produit modulo 2^32, comme le matériel
	u32 mot = (kt & 2) ? 2 : 4;
	u32 a = ((c->ofs[b] << 16 | idx) * mot) & (VRAM_TOTALE - 1);
	if ((a & ~0xFFFu) != c->page) {
		c->page = a & ~0xFFFu;
		c->ptr = octets(c->page);
	}
	const u8 *q = c->ptr ? c->ptr + (a & 0xFFF) : NULL;
	if (kt & 2) {   // 1 mot : signe + 4.10
		u16 w = q ? q[0] << 8 | q[1] : 0;
		*msb = w >> 15;
		*k = signe(w, 15) << 6;
	} else {        // 2 mots : bit 31, couleur de ligne 30-24, coefficient signé 8.16
		u32 w = q ? (u32)q[0] << 24 | q[1] << 16 | q[2] << 8 | q[3] : 0;
		*msb = w >> 31;
		*k = signe(w, 24);
	}
	return true;
}

static void lignes_calculer(void) {
	Param pr[2];
	u32 rpta = ((u32)(reg(RPTAU) & 7) << 16 | (reg(RPTAL) & 0xFFFE)) * 2;
	param_lire(rpta, &pr[0]);
	param_lire(rpta + 0x80, &pr[1]);
	int mode = reg(RPMD) & 3;
	u16 kt = reg(KTCTL);
	Coef coef;
	coef.kt[0] = kt;
	coef.kt[1] = kt >> 8;
	coef.ofs[0] = reg(KTAOF) & 7;
	coef.ofs[1] = (reg(KTAOF) >> 8) & 7;
	coef.page = ~0u;
	coef.ptr = NULL;
	// Termes qui ne dépendent pas de la ligne, par paramètre : mêmes produits qu'avant, calculés une fois par image
	s64 cz[2], fz[2], xp[2], yp[2], ddx[2], ddy[2];
	for (int b = 0; b < 2; b++) {
		const Param *p = &pr[b];
		s64 z0 = (s64)p->zst - ((s64)p->pz << 16);
		cz[b] = MUL(p->c, z0);
		fz[b] = MUL(p->f, z0);
		s64 qx = (s64)(p->px - p->cx) << 16, qy = (s64)(p->py - p->cy) << 16, qz = (s64)(p->pz - p->cz) << 16;
		xp[b] = MUL(p->a, qx) + MUL(p->b, qy) + MUL(p->c, qz) + ((s64)p->cx << 16) + p->mx;
		yp[b] = MUL(p->d, qx) + MUL(p->e, qy) + MUL(p->f, qz) + ((s64)p->cy << 16) + p->my;
		ddx[b] = MUL(p->a, p->dx) + MUL(p->b, p->dy);
		ddy[b] = MUL(p->d, p->dx) + MUL(p->e, p->dy);
	}
	// Ligne sans RBG0 : tout à 0 sauf les décalages du NBG0 et les BG2CNT / BG3CNT ; le reste d'une ligne montrée est écrit plus bas.
	Ligne vide;
	memset(&vide, 0, sizeof(vide));
	vide.ofs[2] = bg1_calc.hofs;   // BG1HOFS / BG1VOFS (NBG0) : aussi dans la plage recopiée à chaque ligne
	vide.ofs[3] = bg1_calc.vofs;
	vide.cnt2 = (cnt_vide & ~3) | prio_r0;
	vide.cnt3 = n1_actif ? n1_cnt : 0;
	u16 cnt2[2] = {(plans[0].cnt & ~3) | prio_r0, (plans[1].cnt & ~3) | prio_r0};
	s32 dernier_kx = 0, dernier_ky = 0;   // pas par pixel déjà calculé pour ce coefficient (lignes voisines au même k)
	s16 dernier_pa = 0, dernier_pc = 0;
	int dernier_b = -1;
	for (int y = 0; y < 192; y++) {
		Ligne *const Lt = &lignes[y], t = vide, *L = &t;   // ligne faite en pile (DTCM), écrite une fois dans la table
		int v = y * 5 / 4, b = mode == 1;
		s32 k = 0;
		bool msb = false, table = coefficient_ligne(&coef, &pr[0], v, 0, &k, &msb);
		if (mode == 2 && table && msb)
			b = 1;
		if (b)
			table = coefficient_ligne(&coef, &pr[1], v, 1, &k, &msb);
		const Param *p = &pr[b];
		const Plan *P = &plans[b];
		if (!P->utilise || !P->ok || (table && msb)) {   // bit de poids fort de sa propre table : ligne transparente
			*Lt = t;
			continue;
		}
		s32 kx = p->kx, ky = p->ky;
		if (table) {
			int md = (kt >> (b ? 10 : 2)) & 3;
			if (md == 0)
				kx = ky = k;
			else if (md == 1)
				kx = k;
			else if (md == 2)
				ky = k;
		}
		// x0 et y0 tiennent sur 32 bits : xst, yst 29 bits (+-2^28), dxst x v < 2^18 x 239, px << 16 : +-2^29 ; somme < 2^30
		s32 x0 = p->xst + p->dxst * v - (s32)((u32)p->px << 16);
		s32 y0 = p->yst + p->dyst * v - (s32)((u32)p->py << 16);
		s64 xs = MUL(p->a, x0) + MUL(p->b, y0) + cz[b];
		s64 ys = MUL(p->d, x0) + MUL(p->e, y0) + fz[b];
		L->cnt2 = cnt2[b];
		if (b != dernier_b || kx != dernier_kx) {
			dernier_pa = pas_ds(MUL(kx, ddx[b]));
			dernier_kx = kx;
		}
		if (b != dernier_b || ky != dernier_ky) {
			dernier_pc = pas_ds(MUL(ky, ddy[b]));
			dernier_ky = ky;
		}
		dernier_b = b;
		L->pa = dernier_pa;
		L->pc = dernier_pc;
		L->x = origine_ds(MUL(kx, xs) + xp[b], P);
		L->y = origine_ds(MUL(ky, ys) + yp[b], P);
		*Lt = t;
	}
	lignes[192] = lignes[191];
}

// Fond de l'écran du bas avec un RBG0 : moyenne des couleurs affichées en haut (grille de 4 x 4 points, points transparents écartés),
// lues dans la carte, les tuiles et les palettes déjà converties de la DS (mélange de couleur et décalage compris). Le fond seul
// (écran arrière ou couleur de ligne) en est le dessous : 018_04, couleur de ligne grise sous un sol vert. Sans point opaque : le
// fond. Adoucie sur quelques images tant que le fond du haut ne change pas (un fondu du jeu passe tel quel).
static u16 fond_bas_rbg0(u16 fond) {
	static u16 lisse;
	static u16 fond_vu = 0xFFFF;
	u32 somme[3] = {0, 0, 0}, nb = 0;
	for (int y = 47; y < 192; y += 48) {
		const Ligne *L = &lignes[y];
		int b = (L->cnt2 & ~3) == (plans[1].cnt & ~3) ? 1 : (L->cnt2 & ~3) == (plans[0].cnt & ~3) ? 0 : -1;
		if (b < 0 || !plans[b].utilise || !plans[b].ok || !posees_ok)
			continue;
		const Plan *P = &plans[b];
		for (int px = 32; px < 256; px += 64) {
			s32 x = (L->x + L->pa * px) >> 8, v = (L->y + L->pc * px) >> 8;
			if (P->repete)
				x &= P->s - 1, v &= P->s - 1;
			else if (x < 0 || v < 0 || x >= P->s || v >= P->s)
				continue;
			u16 e = banque_e[P->base / 2 + (v >> 3) * (P->s >> 3) + (x >> 3)];
			int tx = x & 7, ty = v & 7;
			if (e & BIT(10))
				tx = 7 - tx;
			if (e & BIT(11))
				ty = 7 - ty;
			u8 i = ((const u8 *)banque_d)[b * 0x10000 + (e & 0x3FF) * 64 + ty * 8 + tx];
			if (!i)
				continue;
			u16 c = posees[(e >> 12 & 7) * 256 + i];
			somme[0] += c & 31;
			somme[1] += c >> 5 & 31;
			somme[2] += c >> 10 & 31;
			nb++;
		}
	}
	u16 cible = fond;
	if (nb)
		cible = (somme[0] / nb) | (somme[1] / nb) << 5 | (somme[2] / nb) << 10;
	if (fond != fond_vu) {   // fond du haut changé (fondu, nouvelle salle) : repris tel quel
		fond_vu = fond;
		lisse = cible;
	} else {   // un quart de l'écart par image : 31 niveaux de 0 à 31 en une dizaine d'images, sans saut
		u16 r = 0;
		for (int k = 0; k < 15; k += 5) {
			int a = lisse >> k & 31, d = (cible >> k & 31) - a;
			r |= (a + (d > 0 ? (d + 3) / 4 : -((-d + 3) / 4))) << k;
		}
		lisse = r;
	}
	return lisse;
}

static void registres_poser(const Ligne *L) {
	volatile u32 *r = (volatile u32 *)0x0400000C;
	const u32 *s = (const u32 *)L;
	for (int i = 0; i < 9; i++)
		r[i] = s[i];
}

// Écran titre (choix d'Aru) : ni RBG0 ni 3D ; seulement le fond, le NBG1 (logos, BG3) et le NBG0 (menu, BG1).
static volatile bool titre_mode;
// Vidéo (video.c) : écran principal emprunté (banque D en bitmap), rien posé par vblank_irq ; à la fin, tout est reconverti
// comme en sortie du titre (reprise).
static volatile bool video_ecran, reprise;
static volatile Bg3 titre_bg3;
static volatile u16 titre_bg3cnt;
// NBG1 sans RBG0, hors titre (n1_seul_maj) : posé comme au titre par vblank_irq, avec titre_bg3 / titre_bg3cnt.
static volatile bool n1_seul;
// Générique : le 505 éteint le RBG0 (BGON bit 4) quand le ciel est noir, les étoiles restent. Le chemin normal est gardé (étoiles déjà
// converties, aucune reconversion ni passage par le chemin sans RBG0 : écran gris puis noir) ; seul le BG2 de la DS est éteint.
static volatile bool r0_cache;
static bool r0_cache_pose;
bool vdp2_n1_seul(void) { return n1_seul; }

// À CHAQUE retour vertical, même quand la boucle du jeu saute une image (30 images par seconde) : sans réarmement, le DMA
// continuait au-delà de la table et écrivait n'importe quoi dans BG0HOFS (3D décalée, lignes cassées).
volatile uint32_t vdp2_retours;

// Fondu du jeu (0x0600C8D6 : CLOFEN 0x7F, COA gris) par la luminosité des deux écrans (REG_MASTER_BRIGHT, -16 noir .. 16 blanc),
// posée à chaque retour vertical depuis les registres du jeu : même départ et même durée que le fondu du jeu (palettes_fondu).
// lum_pose : dernière valeur voulue ; une écriture seulement si elle change, ce qui laisse la main aux fondus faits à la main
// (logos, titre, GAME OVER : images.c) tant que le jeu ne demande aucun fondu.
// lum_tenue : noir tenu après la sortie du titre jusqu'au 1er fondu du jeu (ouverture) fini, borné à LUM_TENUE_MAX retours.
#define LUM_TENUE_MAX 900
static int lum_pose;
static bool lum_tenue, lum_vue;
static int lum_tenue_n;

// lum_ds : chargement d'une salle pas préparée alors que l'écran est visible (changement de salle par script sans fondu, ex.
// 082_02 -> 082_00 : la salle ne tient pas dans le groupe, docs/chargeur_de_salle.md §9). Ajout DS, choix d'Aru : la Saturn n'a
// pas de fondu ici, elle n'a pas non plus de gel. Noir posé avant la construction (vdp2_rendu_noir_chargement), tenu jusqu'à la
// 1re image de la salle (vdp2_rendu_ouverture), puis ouverture en LUM_OUVERTURE retours. Un fondu du jeu reste prioritaire.
#define LUM_OUVERTURE 16
static volatile int lum_ds;   // 0 : rien ; -1 : noir tenu ; 1..LUM_OUVERTURE : pas de l'ouverture

static void lum_irq(void) {
	int n = 0;
	bool f = palettes_fondu(&n) && n;
	if (f)
		lum_vue = true;
	else if (lum_tenue && (lum_vue || ++lum_tenue_n > LUM_TENUE_MAX))
		lum_tenue = false;
	int cible = f ? n : lum_tenue ? -16 : 0;
	if (f)
		lum_ds = 0;
	else if (lum_ds < 0)
		cible = -16;
	else if (lum_ds > 0) {
		cible = -16 * (LUM_OUVERTURE - lum_ds) / LUM_OUVERTURE;
		lum_ds = lum_ds < LUM_OUVERTURE ? lum_ds + 1 : 0;
	}
	if (cible != lum_pose) {
		lum_pose = cible;
		setBrightness(3, cible);
	}
}

void vdp2_rendu_noir_tenir(void) {
	lum_tenue = true;
	lum_vue = false;
	lum_tenue_n = 0;
	lum_pose = -16;
}

void vdp2_rendu_noir_chargement(void) {
	lum_ds = -1;
	lum_pose = -16;
	setBrightness(3, -16);   // tout de suite : la construction de la salle gèle l'image en cours
}

void vdp2_rendu_ouverture(void) {
	if (lum_ds < 0)
		lum_ds = 1;
}

void vdp2_rendu_lum_externe(void) {   // luminosité posée à la main : le jeu reprend la main à son prochain fondu
	lum_tenue = false;
	lum_pose = 0;
}

static void vblank_irq(void) {
	vdp2_retours++;
	if (video_ecran) {
		manette_vblank();
		DMA_CR(CANAL) = 0;
		return;
	}
	lum_irq();
	if (cb_y_on) {   // texte du générique en bas : position verticale posée avant la 1re ligne
		REG_BG3X_SUB = 0;
		REG_BG3Y_SUB = cb_y_pose;
	}
	manette_vblank();   // manette lue à chaque retour vertical : aucun appui perdu (main.c)
	DMA_CR(CANAL) = 0;
	int t = table_montree;
	bool pal = (t >= 0 || titre_mode || n1_seul) && pal_pret, pal0 = n0_pal_pret;
	if (pal || pal0) {
		vramSetBankG(VRAM_G_LCD);
		if (pal) {
			memcpy(VRAM_G, posees, 8 * 256 * 2);                  // slot 2 : BG2
			memcpy(VRAM_G + 16 * 256, posees + 2048, 8 * 256 * 2);  // slot 3 : BG3
			pal_pret = false;
		}
		if (pal0) {
			memcpy(VRAM_G + 24 * 256, n0_pal_posee, 256 * 2);      // slot 3, palette 8 : BG1 (NBG0)
			n0_pal_pret = false;
		}
		vramSetBankG(VRAM_G_BG_EXT_PALETTE_SLOT23);
	}
	// BG1 (NBG0), avec ou sans RBG0
	if (bg1_pose.on)
		REG_DISPCNT |= DISPLAY_BG1_ACTIVE | DISPLAY_BG_EXT_PALETTE;
	else
		REG_DISPCNT &= ~DISPLAY_BG1_ACTIVE;
	REG_BG1CNT = bg1_pose.cnt;
	REG_BG1HOFS = bg1_pose.hofs;
	REG_BG1VOFS = bg1_pose.vofs;
	bool alpha0 = bg1_pose.bldcnt & BLEND_ALPHA;
	if (t < 0 && (titre_mode || n1_seul)) {   // écran titre ou NBG1 sans RBG0 : NBG1 (BG3) posé ici, sans table de lignes
		const volatile Bg3 *g = &titre_bg3;
		if (titre_mode)
			BG_PALETTE[0] = fond_pose;   // hors titre, le fond est la couleur d'effacement de la 3D (rendu_fond_couleur)
		REG_BG3CNT = titre_bg3cnt;
		REG_BG3PA = g->pa;
		REG_BG3PB = 0;
		REG_BG3PC = 0;
		REG_BG3PD = g->pd;
		REG_BG3X = g->x;
		REG_BG3Y = g->y;
		if (g->on)
			REG_DISPCNT |= DISPLAY_BG3_ACTIVE | DISPLAY_BG_EXT_PALETTE;
		else
			REG_DISPCNT &= ~DISPLAY_BG3_ACTIVE;
		REG_BLDCNT = alpha0 ? bg1_pose.bldcnt : g->bldcnt;
		REG_BLDALPHA = alpha0 ? bg1_pose.bldalpha : g->bldalpha;
		return;
	}
	if (t < 0) {
		REG_DISPCNT &= ~DISPLAY_BG3_ACTIVE;   // NBG1 éteint (n1_seul faux : son BG3 ne doit pas rester allumé)
		REG_BLDCNT = bg1_pose.bldcnt;
		REG_BLDALPHA = bg1_pose.bldalpha;
		return;
	}
	BG_PALETTE[0] = fond_pose;
	if (r0_cache) {
		REG_DISPCNT &= ~DISPLAY_BG2_ACTIVE;
		r0_cache_pose = true;
	} else if (r0_cache_pose) {
		REG_DISPCNT |= DISPLAY_BG2_ACTIVE;
		r0_cache_pose = false;
	}
	const Bg3 *g = &bg3[t];
	if (g->on)
		REG_DISPCNT |= DISPLAY_BG3_ACTIVE;
	else
		REG_DISPCNT &= ~DISPLAY_BG3_ACTIVE;
	REG_BG3PA = g->pa;
	REG_BG3PB = 0;
	REG_BG3PC = 0;
	REG_BG3PD = g->pd;
	REG_BG3X = g->x;
	REG_BG3Y = g->y;
	REG_BLDCNT = alpha0 ? bg1_pose.bldcnt : g->bldcnt;   // un seul mélange alpha : celui du NBG1 d'abord (n0_maj)
	REG_BLDALPHA = alpha0 ? bg1_pose.bldalpha : g->bldalpha;
	registres_poser(&tables[t][0]);   // ligne 0 tout de suite, les suivantes au HBlank de la précédente
	DMA_SRC(CANAL) = (u32)&tables[t][1];
	DMA_DEST(CANAL) = 0x0400000C;
	DMA_CR(CANAL) = DMA_ENABLE | DMA_REPEAT | DMA_START_HBL | DMA_32_BIT | DMA_SRC_INC | DMA_DST_RESET | 9;
}

// Table calculée : montrée à partir du prochain retour vertical.
static void table_publier(void) {
	DC_FlushRange(lignes, sizeof(tables[0]));
	int t = lignes == tables[1];
	bg3[t] = bg3_calc;
	asm volatile("" ::: "memory");   // bg3[t] écrit avant que l'interruption ne puisse prendre la table t
	table_montree = t;
	lignes = tables[!t];
}

static bool actif;

static int fond_efface = -1;   // couleur d'effacement de la 3D posée sans RBG0 (-1 : à reposer)

static void allumer(bool oui) {
	actif = oui;
	fond_efface = -1;
	pal_cle_ok = suivi_lignes.ok = suivi_n0.ok = false;
	if (oui) {
		REG_DISPCNT |= DISPLAY_BG2_ACTIVE | DISPLAY_BG_EXT_PALETTE;
	} else {
		table_montree = -1;
		DMA_CR(CANAL) = 0;
		Ligne neutre;   // BG0HOFS/VOFS (3D) et BG2 remis à zéro
		memset(&neutre, 0, sizeof(neutre));
		registres_poser(&neutre);
		REG_DISPCNT &= ~(DISPLAY_BG2_ACTIVE | DISPLAY_BG3_ACTIVE | DISPLAY_BG_EXT_PALETTE);
		REG_BLDCNT = 0;
		REG_BG0CNT &= ~3;   // 3D devant, comme sans afficheur
		n1_actif = false;
		n1_nb = 0;
		charge = false;   // rallumé : tout est reconverti
	}
	rendu_fond_transparent(oui);
}

void vdp2_rendu_init(void) {
	vramSetBankD(VRAM_D_MAIN_BG_0x06020000);
	vramSetBankE(VRAM_E_MAIN_BG);
	vramSetBankG(VRAM_G_BG_EXT_PALETTE_SLOT23);
	irqSet(IRQ_VBLANK, vblank_irq);
	irqEnable(IRQ_VBLANK);
}

// Juste après le retour vertical (main.c) : registres de ligne d'abord, puis palettes, puis tuiles et cartes modifiées.
// Mesure par partie (journal perf.txt, perf.h) : temps écoulé depuis la marque précédente, ajouté à la partie i.
#if PERF
#define MARQUE_DEBUT u32 marque_t = cpuGetTiming()
#define MARQUE(i) do { u32 marque_n = cpuGetTiming(); perf_v2[i] += marque_n - marque_t; marque_t = marque_n; } while (0)
#else
#define MARQUE_DEBUT do { } while (0)
#define MARQUE(i) do { } while (0)
#endif

// Écran titre : pas de RBG0 (aucune carte ni tuile convertie, pas de table de lignes ni de DMA en HBlank), pas de 3D (BG0 éteint
// par titre_ecran.c). Cases de tuiles : NBG0 en haut de la fenêtre A, NBG1 juste en dessous ; carte du NBG1 sous celle du NBG0.
static void titre_vblank(void) {
	if (actif)
		allumer(false);
	fond_bas_pose = -1;   // titre_ecran.c garde puis rend la palette du bas : fond reposé après le titre
	if (!titre_mode)
		n0_refaire = true;   // N0_CASES passe à 512
	n0_reserve = N0_CASES;
	priorites();
	n1_place = true;
	n1_base = N0_CARTE - 0x2000;
	palettes();
	n1_maj();
	n0_maj();
	n0_publier();
	titre_bg3cnt = n1_actif ? n1_cnt : 0;
	titre_bg3.on = bg3_calc.on;
	titre_bg3.pa = bg3_calc.pa;
	titre_bg3.pd = bg3_calc.pd;
	titre_bg3.x = bg3_calc.x;
	titre_bg3.y = bg3_calc.y;
	titre_bg3.bldcnt = bg3_calc.bldcnt;
	titre_bg3.bldalpha = bg3_calc.bldalpha;
	titre_mode = true;
	memset(vdp2_pages_sales, 0, sizeof(vdp2_pages_sales));
	memset(verdict, 0, sizeof(verdict));
}

// NBG1 demandé sans RBG0, hors titre. FX de l'explosion du Bilanium (037_01) [vérifié : code traduit] : la native de
// script 0x27C888 appelle 0x293380 n = 2 -> 0x2934B0, qui lit PROGRAM.498 en 0x260000 et règle le NBG1 (0x293480 : caractères
// 256 couleurs en 0x70000, carte 0x7E000) ; les étapes de 498 font varier la palette 6 (CRAM 0xC00), CCRNA et le décalage de
// couleur (COAx : flash blanc). 037_01 n'a pas de RBG0 : avant, la DS ne montrait le NBG1 qu'avec lui (retour avant n1_maj), il ne
// restait que le flash (écran pâle). Même placement qu'au titre : carte sous celle du NBG0, caractères en haut de la fenêtre A
// (RBG0 éteint : toute la fenêtre est libre, il est reconverti en entier à son retour, charge = faux depuis allumer(false)).
static void n1_seul_maj(void) {
	bool voulu = (reg(BGON) & 2) && ((reg(PRINA) >> 8) & 7);
	if (voulu && !n1_seul) {
		plans[0].utilise = plans[1].utilise = false;
		case0_prise = false;
		n1_place = true;
		n1_base = N0_CARTE - 0x2000;
		n1_actif = false;
		n1_refaire = true;
		pal_cle_ok = false;
	}
	if (!voulu) {
		if (n1_seul) {
			n1_actif = false;
			n1_nb = 0;
		}
		n1_seul = false;
		titre_bg3.on = false;
		return;
	}
	palettes();
	n1_maj();
	titre_bg3cnt = n1_actif ? n1_cnt : 0;
	titre_bg3.on = bg3_calc.on;
	titre_bg3.pa = bg3_calc.pa;
	titre_bg3.pd = bg3_calc.pd;
	titre_bg3.x = bg3_calc.x;
	titre_bg3.y = bg3_calc.y;
	titre_bg3.bldcnt = bg3_calc.bldcnt;
	titre_bg3.bldalpha = bg3_calc.bldalpha;
	n1_seul = true;
}

// Gel (main.c) : salle entrée pendant une fermeture de fondu. Rien n'est recalculé ni posé : l'interruption VBlank garde les
// tables de lignes et les palettes déjà posées, la luminosité (lum_irq) continue le fondu. Pages sales et CRAM changée restent
// notées pour la reprise.
static bool gel;
void vdp2_rendu_geler(bool g) { gel = g; }

void vdp2_rendu_video(bool oui) {
	if (!oui)
		reprise = true;
	video_ecran = oui;
	if (oui)
		DMA_CR(CANAL) = 0;
}

void vdp2_rendu_vblank(void) {
	MARQUE_DEBUT;
	if (gel && !titre_ecran_actif())
		return;
	cram_comparer();
	if (titre_ecran_actif()) {
		titre_vblank();
		return;
	}
	if (video_ecran)
		return;
	if (titre_mode || reprise) {   // fin du titre ou de la vidéo : tout reconverti par l'afficheur normal
		titre_mode = false;
		reprise = false;
		titre_bg3.on = false;
		REG_DISPCNT &= ~DISPLAY_BG3_ACTIVE;
		n1_actif = false;
		n1_nb = 0;
		charge = false;
		pal_cle_ok = suivi_n0.ok = false;
		n0_refaire = true;   // N0_CASES revient à 256
	}
	// Réserve du NBG0, fixe pendant tout un contexte : changer de réserve reconvertit tout le fond (76 ms en 033_00, perf.txt d'Aru).
	// Hors combat : 0 seulement si le RBG0 en manque (fonds 443 / 448, 1024 caractères en A) et qu'aucune fenêtre n'est à
	// montrer en haut (ni carnet ouvert : NBG0 du haut caché, même condition que n0_maj), sinon 256 ; demande d'Aru :
	// ciel entier hors combat, coupé seulement quand une interface est en haut (titrage : une reconversion à son début et à sa fin).
	// Combat : décidé une fois par titrages.xml (N0_CASES plus haut) ; avec toutes les
	// inscriptions de combat en bas, 0 : fond entier, NBG0 du haut caché, plus aucune reconversion à chaque page (GO, KO,
	// résultat). Seules reconversions : l'entrée et la sortie du combat (avant : à chaque page F0xx). docs/vdp2.md.
	bool combat = rd16s(0x060FDD44u) == 5;
	Fenetre_rect haut[N0_FENETRES];
	bool n0_cache = carnet_ouvert() || carnet_systeme_actif();
	bool deborde = trop[0] || case0_prise || nb_tuiles[0] > TUILES_MAX - 1 - 256 - (n1_en_b ? 0 : n1_nb);
	int reserve = combat ? (fenetres_combat_en_haut() ? 512 : 0)
	            : deborde && (n0_cache || fenetres_haut(haut, N0_FENETRES) == 0) ? 0 : 256;
	if (combat != combat_mode || reserve != n0_reserve) {   // cases gardées changées : NBG1 et RBG0 reconvertis sous le nouveau plafond
		combat_mode = combat;
		n0_reserve = reserve;
		n1_actif = false;
		n1_nb = 0;
		charge = false;
		pal_cle_ok = suivi_n0.ok = false;
		n0_refaire = true;
	}
	// Montré quand les registres du jeu le demandent, comme sur Saturn (le tick 0x00292858 tourne dans toutes les salles).
	// L'ancienne garde « module de salle traduit chargé » (saturn_module_taille) est retirée : après l'écran titre, 021_03 restait
	// noire avec des registres, une VRAM et une CRAM correctes (captures, rejouées hors DS : la mer est là).
	u16 chctl = reg(CHCTLB);
	bool r0_off = credits_actif() && actif && !(reg(BGON) & 0x10);   // ciel éteint par le générique, calque DS gardé
	bool montrer = ((reg(BGON) & 0x10) || r0_off) && (reg(PRIR) & 7) &&
	               ((chctl >> 12) & 7) == 1 && !(chctl & 0x300);   // 256 couleurs, cellules 1x1, pas de bitmap
	if (montrer != actif)
		allumer(montrer);
	r0_cache = montrer && r0_off;
	n0_bas();   // en premier : tuiles et carte du NBG0 du bas (sa palette : vdp2_rendu_palette_bas)
	cb_maj();   // générique : texte sur le BG3 du bas
	priorites();
	MARQUE(V2_BAS);
	if (montrer && n1_seul) {   // RBG0 revenu : NBG1 repris par le chemin normal (lignes)
		n1_seul = false;
		titre_bg3.on = false;
	}
	if (!montrer) {
		n1_seul_maj();   // avant le fond : palettes() pose fond_pose / fond_bas_calc, recalculés juste après
		// Écran arrière (BKTA, couleur de la ligne 0) et son décalage (CLOFEN bit 5) : fondus du jeu, ex. 0x0600C8D6 (CLOFEN 0x7F,
		// COA = 0x060FDD3C) au début des combats [vérifié : dump Saturn BLANCDEBUTCOMBAT, 0x060FDD3C = 0xF0, fond gris clair].
		u16 f = mot16(((u32)(reg(BKTAU) & 7) << 16 | reg(BKTAL)) * 2) & 0x7FFF;
		bool decale = decal_lire(5);
		if (decale)
			f = decaler(f);
		if (f != fond_efface) {
			fond_efface = f;
			rendu_fond_couleur(f);
		}
		fond_bas_calc = cb_fond(f);
		fond_bas_poser();
		b_palette();   // fond du bas ou niveau WINDOW changés : couleurs à bit 15 du NBG0 du bas
		if (!n1_seul)
			bg3_calc.bldcnt = 0;   // NBG1 éteint avec le RBG0 : mélange libre pour le NBG0
		n0_maj();              // NBG0 montré aussi sans RBG0 (titrages sur écran noir)
		MARQUE(V2_N0);
		n0_publier();
		MARQUE(V2_LIG);
		memset(vdp2_pages_sales, 0, sizeof(vdp2_pages_sales));
		memset(verdict, 0, sizeof(verdict));
		MARQUE(V2_FIN);
		return;
	}
	palettes();               // calculées ici, posées dans la banque G par l'interruption VBlank suivante (vblank_irq)
	MARQUE(V2_PAL);
	bool premier = !charge;   // cartes posées avant les lignes (BG2CNT de chaque plan)
	if (premier)
		charger();
	MARQUE(V2_CHARG);
	n1_maj();                 // avant le charger() suivant : il reprend les empreintes des pages quand la disposition change
	MARQUE(V2_N1);
	n0_maj();                 // après n1_maj (mélange alpha), avant lignes_calculer (BG1HOFS/VOFS dans la table de lignes)
	MARQUE(V2_N0);
	// Lignes : entrées hors registres et VRAM (paramètres, coefficients : pages lues) = plans, priorités, NBG1, BG1HOFS/VOFS
	struct { Plan p[2]; u16 cnt_vide, n1_cnt, hofs, vofs; int prio; bool n1, titre; Bg3 g; } e;
	memset(&e, 0, sizeof(e));
	memcpy(e.p, plans, sizeof(plans));
	e.cnt_vide = cnt_vide;
	e.n1_cnt = n1_cnt;
	e.hofs = bg1_calc.hofs;
	e.vofs = bg1_calc.vofs;
	e.prio = prio_r0;
	e.n1 = n1_actif;
	e.g = bg3_calc;
	_Static_assert(sizeof(e) <= ETAT_MAX, "etat des lignes");
	if (premier || table_montree < 0)   // cartes reposées ou table jamais montrée : lignes refaites
		suivi_lignes.ok = false;
	if (!suivi_inchange(&suivi_lignes, false, &e, sizeof(e))) {
		lignes_calculer();
		suivi_fin();
		table_publier();
	}
	n0_publier();
	fond_bas_calc = cb_fond(fond_bas_rbg0(fond_pose));
	fond_bas_poser();
	b_palette();   // fond du bas ou niveau WINDOW changés : couleurs à bit 15 du NBG0 du bas
	MARQUE(V2_LIG);
	if (!premier)
		charger();
	MARQUE(V2_CHARG);
	memset(vdp2_pages_sales, 0, sizeof(vdp2_pages_sales));
	memset(verdict, 0, sizeof(verdict));
	MARQUE(V2_FIN);
}

