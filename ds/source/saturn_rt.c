#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef ARM9
#include <nds.h>
#include <setjmp.h>
#include "images.h"
#include "sprites.h"
#endif

#define SATURN_RT_INTERNE   // définitions des accès (les versions en ligne de saturn_rt.h sont pour les autres fichiers)
#include "saturn_rt.h"
#include "liste_vdp1.h"
#include "son.h"
#include "video.h"
#include "cd_pistes.h"   // durées des pistes du CD (outils/son/exporter_cd.py)
#include "dialogue.h"
#include "fenetres.h"
#include "sauvegarde.h"
#include "titre.h"
#include "modules.h"
#include "perf.h"
#include "vdp2_rendu.h"
#include "salle_ram.h"
#include "service_feux.h"
#include "feux.h"
bool rendu_objet_a_lecran(uint32_t o);   // rendu.c (rendu.h)

// Mémoires rapides de la DS (docs/performance.md §2) : la DTCM (16 Ko) et l'ITCM (32 Ko) ne passent
// pas par les caches de 4 et 8 Ko, que la RAM Saturn (2 Mo) et le code traduit (662 Ko) vident sans cesse. Registres du SH-2 en
// DTCM, accès mémoire rd/wr en ITCM. Sans long_call : l'ITCM (0x01FF8000) est à portée d'appel direct du code (à voir dans la map).
#if defined(ARM9)
#define EN_DTCM __attribute__((section(".dtcm.sh2")))
#define EN_ITCM __attribute__((section(".itcm.sh2")))
#else
#define EN_DTCM
#define EN_ITCM
#endif
EN_DTCM uint32_t R[16], T, GBR, PR, MACL, MACH;
EN_DTCM uint32_t SR_M, SR_Q;
#if OPTI_RAM_MOTS
EN_DTCM ram8 *saturn_mots_hi, *saturn_mots_lo;   // rangement en mots (saturn_ram.h, F3b)
#else
EN_DTCM uint8_t *saturn_hi, *saturn_lo;
#endif
uint8_t *saturn_vdp2_cram;
uint8_t saturn_vdp2_reg[VDP2_REG_TAILLE];
bool saturn_systeme_actif;
bool saturn_titre_actif;

#define HI_BASE 0x06000000u
#define LO_BASE 0x00200000u
#define TAILLE 0x100000u

// page k prêtée (0-255 : RAM haute, 256-511 : RAM basse ; saturn_rt.h)
static inline bool page_pretee(uint32_t k) { return saturn_pretees[k >> 5] >> (k & 31) & 1; }

// OPTI_RAM_MOTS : RAM haute et basse seulement ; les registres VDP2 (ordre Saturn) passent à côté (autre_lire, autre_ecrire).
static inline ram8 *adresse(uint32_t a, bool ecriture) {
	if ((a & 0xF0000000u) == 0x40000000u)   // 0x40000000-0x4FFFFFFF : purge de cache du SH-2, pas de mémoire
		return 0;
	a &= 0x0FFFFFFFu;
	if (a - HI_BASE < TAILLE) {
		if (SATURN_PRETEE_ZONE(a) && page_pretee((a - HI_BASE) >> 12))
			return ecriture ? saturn_page_rendue_ecrite(a) : saturn_page_rendue(a);
		return SATURN_HI + (a - HI_BASE);
	}
	if (a - LO_BASE < TAILLE) {
		if (SATURN_PRETEE_ZONE(a) && page_pretee(256 + ((a - LO_BASE) >> 12)))
			return ecriture ? saturn_page_rendue_ecrite(a) : saturn_page_rendue(a);
		return SATURN_LO + (a - LO_BASE);
	}
#if !OPTI_RAM_MOTS
	if (a - VDP2_REG < VDP2_REG_TAILLE)
		return saturn_vdp2_reg + (a - VDP2_REG);
#endif
	return 0;
}

// Accès direct (docs/performance.md §2) : les parties de la RAM Saturn sans page prêtée : RAM haute 0x06027000-0x060FFFFF
// (au-dessus des programmes résidents : pile 0x060FFF00, objets 0x060DEF00, variables 0x060FDxxx), RAM basse 0x002A3000-0x002FFFFF
// (variables du système 0x2D0xxx, 0x2FBxxx) et 0x00200000-0x0027BFFF (optimisation feux d'artifice : modules de code lus en
// 0x260000 et leurs tableaux, ex. particules et commandes VDP1 des bouquets de 445). Une comparaison au lieu de huit, pour tout
// code qui passe par rd/wr : routines traduites, modules, code à la main, traductions à venir. Toute autre adresse (programmes,
// pages prêtées, miroirs 0x2xxxxxxx, diviseur, matériel) suit le chemin habituel : même résultat.
_Static_assert(!SATURN_PRETEE_ZONE(0x06027000u) && !SATURN_PRETEE_ZONE(0x060FFFFFu) && !SATURN_PRETEE_ZONE(0x002A3000u)
               && !SATURN_PRETEE_ZONE(0x002FFFFFu) && !SATURN_PRETEE_ZONE(0x00200000u) && !SATURN_PRETEE_ZONE(0x0027BFFFu),
               "acces direct hors des pages pretees");
static inline ram8 *directe(uint32_t a) {
	if (a - 0x06027000u < 0x000D9000u)
		return SATURN_HI + (a - HI_BASE);
	if (a - 0x002A3000u < 0x0005D000u)
		return SATURN_LO + (a - LO_BASE);
	if (a - 0x00200000u < 0x0007C000u)
		return SATURN_LO + (a - LO_BASE);
	return 0;
}

#if OPTI_RAM_MOTS
// F3b (saturn_ram.h) : ordre Saturn <-> mots natifs, chaque mot de 4 octets retourné (p aligné sur 4, n multiple de 4). Sa propre
// inverse : fichiers lus (hi.bin, lo.bin, pages rendues, fichiers du disque) et captures écrites (ds_wram_*.bin, ordre Ymir).
static void ram_permuter(void *p, uint32_t n) {
	ram_mot32 *m = p;
	for (uint32_t i = 0; i < n / 4; i++)
		m[i] = __builtin_bswap32(m[i]);
}

void ram_vers_octets(uint8_t *d, const ram8 *s, uint32_t n) {
	for (; n && ((uintptr_t)s & 3u); n--)
		*d++ = RAM_O8(s++);
	for (; n >= 4; n -= 4, s += 4, d += 4) {
		const uint32_t v = RAM_L32A(s);
		d[0] = (uint8_t)(v >> 24);
		d[1] = (uint8_t)(v >> 16);
		d[2] = (uint8_t)(v >> 8);
		d[3] = (uint8_t)v;
	}
	for (; n; n--)
		*d++ = RAM_O8(s++);
}
#endif

// --- Pages prêtées (saturn_rt.h, docs/ram.md) ---
uint32_t saturn_pretees[16];
static ram8 *rendues[512];   // page neuve donnée au jeu pour une page prêtée qu'il a touchée (NULL = pas encore touchée)
static uint32_t ecrites[16];     // page rendue écrite par le jeu (sinon identique à hi.bin / lo.bin : rendue au tas à l'entrée de salle)
static const char *fichier_ram[2] = {"nitro:/saturn/hi.bin", "nitro:/saturn/lo.bin"};
// hi.bin / lo.bin gardés ouverts, sans tampon (lectures de 4 Ko) : chaque page rendue relue coûtait un fopen de nitro:/ (10 à 16 ms,
// colonne « ouvrir » de perf.txt), et saturn_pages_alleger en fait relire à chaque entrée de salle. Fermés par saturn_init.
static FILE *fichier_ram_f[2];
static FILE *ram_fichier(int i) {
	if (!fichier_ram_f[i]) {
		PERF_LENT_DEBUT;
		fichier_ram_f[i] = fopen(fichier_ram[i], "rb");
		PERF_LENT_FIN(L_OUVRIR);
		if (fichier_ram_f[i])
			setvbuf(fichier_ram_f[i], NULL, _IONBF, 0);
	}
	return fichier_ram_f[i];
}


bool saturn_pretee_bits(uint32_t a) {
	return page_pretee(a - HI_BASE < TAILLE ? (a - HI_BASE) >> 12 : 256 + ((a - LO_BASE) >> 12));
}

bool saturn_ram_allouer(void) {
	if (!SATURN_HI)   // malloc : aligné sur 8 (rangement en mots, saturn_ram.h)
		SATURN_HI = malloc(TAILLE);
	if (!SATURN_LO)
		SATURN_LO = malloc(TAILLE);
	for (uint32_t k = 0; k < 512; k++)
		if (SATURN_PRETEE(k < 256 ? HI_BASE + (k << 12) : LO_BASE + ((k - 256) << 12)))
			saturn_pretees[k >> 5] |= 1u << (k & 31);
	return SATURN_HI && SATURN_LO;
}

// Mémoire de la réserve VDP2 (octets dans l'ordre Saturn, vdp2.c) : pas de la RAM du jeu.
uint8_t *saturn_page_pretee(int i) {
	for (uint32_t k = 0; k < 512; k++)
		if (page_pretee(k) && !i--)
			return k < 256 ? RAM_BRUT(SATURN_HI + (k << 12)) : RAM_BRUT(SATURN_LO + ((k - 256) << 12));
	return NULL;
}

// Le jeu touche une page prêtée : page neuve prise dans le tas, remplie avec le contenu de départ (hi.bin / lo.bin : ces pages ne
// sont jamais écrites avant, puisqu'elles sont rendues dès le premier accès). Gardée jusqu'au prochain saturn_init.
// Nombre de pages prêtées rendues au jeu (perf.c, audit RAM).
int saturn_pages_rendues(void) {
	int n = 0;
	for (int k = 0; k < 512; k++)
		n += rendues[k] != NULL;
	return n;
}

// Pages rendues seulement lues : rendues au tas (fil « Trouver la RAM qui ne remonte pas »). Mesure du manoir (perf.txt
// d'Aru, 068_01) : 10 pages rendues en partie longue (84 Ko libres) contre 1 après rechargement (120 Ko) ; dans le dump de la partie,
// les 9 pages en plus sont identiques à hi.bin / lo.bin (seulement lues). Relues du fichier au prochain accès, comme la 1re fois.
// Appelé à l'entrée de salle (main.c, charger) : aucun pointeur vers une page rendue n'est gardé d'une image à l'autre.
void saturn_pages_alleger(void) {
	for (int k = 0; k < 512; k++)
		if (rendues[k] && !(ecrites[k >> 5] >> (k & 31) & 1)) {
			free(rendues[k]);
			rendues[k] = NULL;
		}
}

ram8 *saturn_page_rendue_ecrite(uint32_t a) {
	ram8 *p = saturn_page_rendue(a);
	if (p) {
		a &= 0x0FFFFFFFu;
		uint32_t k = a - HI_BASE < TAILLE ? (a - HI_BASE) >> 12 : 256 + ((a - LO_BASE) >> 12);
		ecrites[k >> 5] |= 1u << (k & 31);
	}
	return p;
}

ram8 *saturn_page_rendue(uint32_t a) {
	a &= 0x0FFFFFFFu;
	bool haut = a - HI_BASE < TAILLE;
	uint32_t o = a - (haut ? HI_BASE : LO_BASE), k = (haut ? 0 : 256) + (o >> 12);
	if (!rendues[k]) {
		ram8 *p = malloc(0x1000);
		FILE *f = p ? ram_fichier(haut ? 0 : 1) : NULL;
		if (!f || fseek(f, o & ~0xFFFu, SEEK_SET) || fread(p, 1, 0x1000, f) != 0x1000) {
			free(p);
			return NULL;
		}
#if OPTI_RAM_MOTS
		ram_permuter(p, 0x1000);   // hi.bin / lo.bin en ordre Saturn -> mots
#endif
		rendues[k] = p;
	}
	return rendues[k] + (o & 0xFFFu);
}

// Octets de a à a + n - 1 (n > 0) en RAM haute ou basse, d'un seul tenant dans saturn_hi / saturn_lo (aucune page prêtée).
static __attribute__((unused)) bool sans_pretee(uint32_t a, uint32_t n) {
	uint32_t base = a - HI_BASE < TAILLE ? HI_BASE : LO_BASE, k0 = (a - base) >> 12, k1 = (a + n - 1 - base) >> 12;
	for (uint32_t k = k0; k <= k1; k++)
		if (page_pretee((base == LO_BASE ? 256 : 0) + k))
			return false;
	return true;
}

// Octets à partir de a (adresse Saturn masquée) jusqu'à la fin de la RAM, au plus n : la page de a seule si elle est prêtée, sinon
// jusqu'à la page prêtée suivante. Pour copier un fichier ou un bloc page par page.
static uint32_t contigu(uint32_t a, uint32_t n) {
	uint32_t base = a - HI_BASE < TAILLE ? HI_BASE : LO_BASE, o = a - base, b = base == LO_BASE ? 256 : 0;
	uint32_t f = (o | 0xFFFu) + 1;
	if (!page_pretee(b + (o >> 12)))
		while (f < TAILLE && !page_pretee(b + (f >> 12)))
			f += 0x1000;
	return f - o < n ? f - o : n;
}

#if !OPTI_RAM_MOTS
EN_ITCM uint32_t rd8(uint32_t a) {
	ram8 *p = directe(a);
	if (!p && !(p = adresse(a, false)))
		return MATERIEL_LIRE(a, 1);
	return p[0];
}
EN_ITCM uint32_t rd8s(uint32_t a) { return (uint32_t)(int32_t)(int8_t)rd8(a); }
EN_ITCM uint32_t rd16s(uint32_t a) {
	ram8 *p = directe(a);
	if (!p && !(p = adresse(a, false)))
		return (uint32_t)(int32_t)(int16_t)MATERIEL_LIRE(a, 2);
	return (uint32_t)(int32_t)(int16_t)((p[0] << 8) | p[1]);
}
#endif
// Diviseur du SH-2 (0xFFFFFF00) : utilisé par le jeu (ex. table de projection 0x06012814). Écrire DVDNT (0x04) ou DVDNTL (0x14)
// lance la division ; quotient dans DVDNT / DVDNTL, reste dans DVDNTH (0x10). Division par zéro : valeur saturée [supposé].
// 0x18 / 0x1C sont les miroirs de DVDNTH / DVDNTL : l'arc tangente 0x06012B16 lit son quotient en 0x1C (docs\camera.md).
EN_DTCM static uint32_t div_reg[8];
static inline unsigned div_index(uint32_t a) {
	unsigned i = (a >> 2) & 7;
	return i >= 6 ? i - 2 : i;
}
static void diviser(int64_t dividende) {
	int32_t d = (int32_t)div_reg[0];
#ifdef ARM9
	// Diviseur matériel de la DS (64/32 bits, quotient 64 bits et reste) : mêmes résultats que / et %, sans la division 64 bits
	// logicielle (des centaines de cycles ; 240 par image dans la table de coefficients du RBG0, 0x00292508).
	int64_t q = dividende < 0 ? INT32_MIN : INT32_MAX, r = 0;
	if (d) {
		REG_DIVCNT = DIV_64_32;
		REG_DIV_NUMER = dividende;
		REG_DIV_DENOM_L = d;
		while (REG_DIVCNT & DIV_BUSY)
			;
		q = REG_DIV_RESULT;
		r = REG_DIVREM_RESULT_L;
	}
#else
	int64_t q = d ? dividende / d : (dividende < 0 ? INT32_MIN : INT32_MAX);
	int64_t r = d ? dividende % d : 0;
#endif
	if (q > INT32_MAX) q = INT32_MAX;
	if (q < INT32_MIN) q = INT32_MIN;
	div_reg[1] = div_reg[5] = (uint32_t)q;
	div_reg[4] = (uint32_t)r;
}

#if OPTI_RAM_MOTS
// F3b, rangement en mots (saturn_ram.h). Chemin rapide : zone directe (comme directe()) ET adresse alignée, en une comparaison :
// rotation de (a - début) de log2(taille) bits, les bits bas non nuls passent en tête et la valeur sort de la plage.
// Puis le chemin habituel, dans le même ordre qu'avant : diviseur, adresse() (pages prêtées, miroirs), registres VDP2 en ordre Saturn,
// matériel. Adresse non alignée dans la RAM (jamais faite par le SH-2) : octet par octet, même valeur qu'avant.
static inline uint32_t ror_(uint32_t x, unsigned n) { return x >> n | x << (32 - n); }
#define DIRECTE_HI(a, l) (ror_((a) - 0x06027000u, l) < (0x000D9000u >> (l)))
#define DIRECTE_LO(a, l) (ror_((a) - 0x002A3000u, l) < (0x0005D000u >> (l)))
#define DIRECTE_LO_BAS(a, l) (ror_((a) - 0x00200000u, l) < (0x0007C000u >> (l)))   // modules 0x260000 (optimisation feux d'artifice)
#define MOT_HI(a) ((uintptr_t)saturn_mots_hi + ((a) - HI_BASE))
#define MOT_LO(a) ((uintptr_t)saturn_mots_lo + ((a) - LO_BASE))
#if PERF
uint32_t saturn_non_alignes;   // accès 16 / 32 bits non alignés à la RAM vus (perf.txt) : 0 attendu
#define NON_ALIGNE() (saturn_non_alignes++)
#else
#define NON_ALIGNE() ((void)0)
#endif
static inline bool reg_vdp2(uint32_t a) {
	return (a & 0xF0000000u) != 0x40000000u && (a & 0x0FFFFFFFu) - VDP2_REG < VDP2_REG_TAILLE;
}
static inline uint8_t *reg_p(uint32_t a) { return saturn_vdp2_reg + ((a & 0x0FFFFFFFu) - VDP2_REG); }
// Registres VDP2 (ordre Saturn, mêmes octets lus qu'avant), sinon matériel
static uint32_t autre_lire(uint32_t a, int t) {
	if (!reg_vdp2(a))
		return MATERIEL_LIRE(a, t);
	const uint8_t *p = reg_p(a);
	uint32_t v = 0;
	for (int i = 0; i < t; i++)
		v = v << 8 | p[i];
	return v;
}
static void autre_ecrire(uint32_t a, uint32_t v, int t) {
	if (!reg_vdp2(a)) {
		MATERIEL_ECRIRE(a, v, t);
		return;
	}
	uint8_t *p = reg_p(a);
	for (int i = 0; i < t; i++)
		p[i] = (uint8_t)(v >> (8 * (t - 1 - i)));
}
EN_ITCM uint32_t rd8(uint32_t a) {
	if (a - 0x06027000u < 0x000D9000u)
		return RAM_O8(MOT_HI(a));
	if (a - 0x002A3000u < 0x0005D000u || a - 0x00200000u < 0x0007C000u)
		return RAM_O8(MOT_LO(a));
	const ram8 *p = adresse(a, false);
	return p ? RAM_O8(p) : autre_lire(a, 1);
}
EN_ITCM uint32_t rd8s(uint32_t a) { return (uint32_t)(int32_t)(int8_t)rd8(a); }
EN_ITCM uint32_t rd16s(uint32_t a) {
	if (DIRECTE_HI(a, 1))
		return (uint32_t)(int32_t)(int16_t)RAM_L16A(MOT_HI(a));
	if (DIRECTE_LO(a, 1) || DIRECTE_LO_BAS(a, 1))
		return (uint32_t)(int32_t)(int16_t)RAM_L16A(MOT_LO(a));
	const ram8 *p = adresse(a, false);
	if (!p)
		return (uint32_t)(int32_t)(int16_t)autre_lire(a, 2);
	if (a & 1u) {
		NON_ALIGNE();
		return (uint32_t)(int32_t)(int16_t)(RAM_O8(p) << 8 | RAM_O8(p + 1));
	}
	return (uint32_t)(int32_t)(int16_t)RAM_L16A(p);
}
EN_ITCM uint32_t rd32(uint32_t a) {
	if (DIRECTE_HI(a, 2))
		return RAM_L32A(MOT_HI(a));
	if (DIRECTE_LO(a, 2) || DIRECTE_LO_BAS(a, 2))
		return RAM_L32A(MOT_LO(a));
	if ((a & 0xFFFFFFE0u) == 0xFFFFFF00u)
		return div_reg[div_index(a)];
	const ram8 *p = adresse(a, false);
	if (!p)
		return autre_lire(a, 4);
	if (a & 3u) {
		NON_ALIGNE();
		return (uint32_t)RAM_O8(p) << 24 | (uint32_t)RAM_O8(p + 1) << 16 | (uint32_t)RAM_O8(p + 2) << 8 | RAM_O8(p + 3);
	}
	return RAM_L32A(p);
}
EN_ITCM void wr8(uint32_t a, uint32_t v) {
	if (a - 0x06027000u < 0x000D9000u) {
		RAM_O8(MOT_HI(a)) = (uint8_t)v;
		return;
	}
	if (a - 0x002A3000u < 0x0005D000u || a - 0x00200000u < 0x0007C000u) {
		RAM_O8(MOT_LO(a)) = (uint8_t)v;
		return;
	}
	ram8 *p = adresse(a, true);
	if (p)
		RAM_O8(p) = (uint8_t)v;
	else
		autre_ecrire(a, v, 1);
}
EN_ITCM void wr16(uint32_t a, uint32_t v) {
	if (DIRECTE_HI(a, 1)) {
		RAM_E16A(MOT_HI(a), v);
		return;
	}
	if (DIRECTE_LO(a, 1) || DIRECTE_LO_BAS(a, 1)) {
		RAM_E16A(MOT_LO(a), v);
		return;
	}
	ram8 *p = adresse(a, true);
	if (!p) {
		autre_ecrire(a, v, 2);
	} else if (a & 1u) {
		NON_ALIGNE();
		RAM_O8(p) = (uint8_t)(v >> 8);
		RAM_O8(p + 1) = (uint8_t)v;
	} else {
		RAM_E16A(p, v);
	}
}
EN_ITCM void wr32(uint32_t a, uint32_t v) {
	if (DIRECTE_HI(a, 2)) {
		RAM_E32A(MOT_HI(a), v);
		return;
	}
	if (DIRECTE_LO(a, 2) || DIRECTE_LO_BAS(a, 2)) {
		RAM_E32A(MOT_LO(a), v);
		return;
	}
	if ((a & 0xFFFFFFE0u) == 0xFFFFFF00u) {
		unsigned i = div_index(a);
		div_reg[i] = v;
		if (i == 1)
			diviser((int32_t)v);
		else if (i == 5)
			diviser((int64_t)(((uint64_t)div_reg[4] << 32) | v));
		return;
	}
	ram8 *p = adresse(a, true);
	if (!p) {
		autre_ecrire(a, v, 4);
	} else if (a & 3u) {
		NON_ALIGNE();
		RAM_O8(p) = (uint8_t)(v >> 24);
		RAM_O8(p + 1) = (uint8_t)(v >> 16);
		RAM_O8(p + 2) = (uint8_t)(v >> 8);
		RAM_O8(p + 3) = (uint8_t)v;
	} else {
		RAM_E32A(p, v);
	}
}
#else
EN_ITCM uint32_t rd32(uint32_t a) {
	ram8 *p = directe(a);
	if (!p) {
		if ((a & 0xFFFFFFE0u) == 0xFFFFFF00u)
			return div_reg[div_index(a)];
		if (!(p = adresse(a, false)))
			return MATERIEL_LIRE(a, 4);
	}
	return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}
EN_ITCM void wr8(uint32_t a, uint32_t v) {
	ram8 *p = directe(a);
	if (!p && !(p = adresse(a, true))) {
		MATERIEL_ECRIRE(a, v, 1);
		return;
	}
	p[0] = (uint8_t)v;
}
EN_ITCM void wr16(uint32_t a, uint32_t v) {
	ram8 *p = directe(a);
	if (!p && !(p = adresse(a, true))) {
		MATERIEL_ECRIRE(a, v, 2);
		return;
	}
	p[0] = (uint8_t)(v >> 8);
	p[1] = (uint8_t)v;
}
EN_ITCM void wr32(uint32_t a, uint32_t v) {
	ram8 *p = directe(a);
	if (!p) {
		if ((a & 0xFFFFFFE0u) == 0xFFFFFF00u) {
			unsigned i = div_index(a);
			div_reg[i] = v;
			if (i == 1)
				diviser((int32_t)v);
			else if (i == 5)
				diviser((int64_t)(((uint64_t)div_reg[4] << 32) | v));
			return;
		}
		if (!(p = adresse(a, true))) {
			MATERIEL_ECRIRE(a, v, 4);
			return;
		}
	}
	p[0] = (uint8_t)(v >> 24);
	p[1] = (uint8_t)(v >> 16);
	p[2] = (uint8_t)(v >> 8);
	p[3] = (uint8_t)v;
}
#endif
#if OPTI_RAM_MOTS && PERF
// Autotest du rangement en mots (F3b), après chaque saturn_init : 512 adresses tirées dans la RAM haute et basse hors pages prêtées
// (zone directe et chemin habituel), mot écrit par wr32 puis relu par rd8, rd16s, rd32 alignés et non alignés, octets écrits par
// wr8 et demi-mots par wr16 relus par rd32 ; chaque mot remis à sa valeur. Erreurs dans perf.txt (0 attendu ; alerte « ram_mots »).
uint32_t saturn_autotest_erreurs, saturn_autotest_n;
static void saturn_ram_autotest(void) {
	uint32_t x = 0x2545F491u, e = 0, n = 0;
	for (int k = 0; k < 512; k++) {
		x ^= x << 13;
		x ^= x >> 17;
		x ^= x << 5;
		const uint32_t a = ((k & 1) ? HI_BASE : LO_BASE) + (x & (TAILLE - 8) & ~3u);
		if (saturn_pretee(a) || saturn_pretee(a + 4))
			continue;
		n++;
		const uint32_t v0 = rd32(a), v1 = rd32(a + 4), v = x * 0x9E3779B1u, w = ~v;
		wr32(a, v);
		wr32(a + 4, w);
		e += rd8(a) != v >> 24 || rd8(a + 1) != (v >> 16 & 0xFF) || rd8(a + 2) != (v >> 8 & 0xFF) || rd8(a + 3) != (v & 0xFF);
		e += rd16s(a) != (uint32_t)(int32_t)(int16_t)(v >> 16) || rd16s(a + 2) != (uint32_t)(int32_t)(int16_t)v;
		e += rd8s(a) != (uint32_t)(int32_t)(int8_t)(v >> 24);
		e += rd32(a + 1) != (v << 8 | w >> 24) || rd32(a + 2) != (v << 16 | w >> 16) || rd32(a + 3) != (v << 24 | w >> 8);
		e += rd16s(a + 3) != (uint32_t)(int32_t)(int16_t)((v & 0xFF) << 8 | w >> 24);
		wr8(a + 1, 0x5A);
		wr16(a + 2, 0xC3A5);
		e += rd32(a) != ((v & 0xFF000000u) | 0x5AC3A5u);
		wr32(a + 2, 0x01020304u);   // non aligné : octets a + 2 .. a + 5
		wr16(a + 5, 0xEEDD);        // non aligné
		e += rd32(a) != (((v & 0xFF000000u) | 0x5A0000u) | 0x0102u) || rd32(a + 4) != ((0x03EEDDu << 8) | (w & 0xFF));
		wr32(a, v0);
		wr32(a + 4, v1);
		e += rd32(a) != v0 || rd32(a + 4) != v1;
	}
	saturn_autotest_erreurs = e;
	saturn_autotest_n = n;
	saturn_non_alignes = 0;   // accès non alignés faits par l'autotest
}
#endif
// Appelées par les accès en ligne (saturn_rt.h) pour une adresse constante du diviseur ou non alignée : le diviseur d'abord, sans
// passer par les zones de RAM (optimisation feux d'artifice : 2 048 accès au diviseur par image et par bouquet). Même effet que
// rd32 / wr32 sur le diviseur.
EN_ITCM uint32_t rd32_lent(uint32_t a) {
	if ((a & 0xFFFFFFE0u) == 0xFFFFFF00u)
		return div_reg[div_index(a)];
	return rd32(a);
}
EN_ITCM void wr32_lent(uint32_t a, uint32_t v) {
	if ((a & 0xFFFFFFE0u) == 0xFFFFFF00u) {
		unsigned i = div_index(a);
		div_reg[i] = v;
		if (i == 1)
			diviser((int32_t)v);
		else if (i == 5)
			diviser((int64_t)(((uint64_t)div_reg[4] << 32) | v));
		return;
	}
	wr32(a, v);
}

#if CAPTURE_RAM
// Fichiers sans tampon : fwrite part directement des tableaux de la RAM Saturn, rien n'est alloué. docs/debug.md
static void ecrire_direct(const char *chemin, const void *src, size_t n) {
	FILE *f = fopen(chemin, "wb");
	if (!f)
		return;
	setvbuf(f, NULL, _IONBF, 0);
	fwrite(src, 1, n, f);
	fclose(f);
}
static uint32_t mode_cede[20];   // état de la coroutine du jeu à la dernière image rendue (ceder), pour ds_mode.bin

// RAM haute ou basse telle que le jeu la voit : page prêtée = page rendue, sinon son contenu de départ (relu de hi.bin / lo.bin par
// morceaux de 256 octets), pas la réserve VDP2 qu'elle porte.
#if OPTI_RAM_MOTS
// F3b : n octets (n multiple de 256, aligné) de la RAM en mots écrits dans l'ordre Saturn (format des dumps Ymir), par 256 octets.
static void fwrite_saturn(const ram8 *p, uint32_t n, FILE *f) {
	uint32_t t[64];
	for (uint32_t i = 0; i < n; i += sizeof t) {
		const ram_mot32 *m = (const ram_mot32 *)(p + i);
		for (uint32_t k = 0; k < 64; k++)
			t[k] = __builtin_bswap32(m[k]);
		fwrite(t, 1, sizeof t, f);
	}
}
#define FWRITE_RAM(p, n, f) fwrite_saturn(p, n, f)
#else
#define FWRITE_RAM(p, n, f) fwrite(p, 1, n, f)
#endif
static void ecrire_ram(const char *chemin, const ram8 *ram, uint32_t base) {
	FILE *f = fopen(chemin, "wb");
	if (!f)
		return;
	setvbuf(f, NULL, _IONBF, 0);
	uint32_t b = base == LO_BASE ? 256 : 0;
	for (uint32_t o = 0; o < TAILLE;) {
		uint32_t n = contigu(base + o, TAILLE - o);
		uint32_t k = b + (o >> 12);
		if (!page_pretee(k))
			FWRITE_RAM(ram + o, n, f);
		else if (rendues[k])
			FWRITE_RAM(rendues[k], 0x1000, f);
		else {
			uint8_t t[256];
			FILE *s = fopen(fichier_ram[b ? 1 : 0], "rb");
			bool ok = s && !fseek(s, o, SEEK_SET);
			for (uint32_t i = 0; i < 0x1000; i += sizeof t) {
				if (!ok || fread(t, 1, sizeof t, s) != sizeof t)
					memset(t, 0, sizeof t);
				fwrite(t, 1, sizeof t, f);
			}
			if (s)
				fclose(s);
		}
		o += n;
	}
	fclose(f);
}

void saturn_ram_exporter(void) {
	ecrire_ram("fat:/ds_wram_hi.bin", SATURN_HI, HI_BASE);
	ecrire_ram("fat:/ds_wram_lo.bin", SATURN_LO, LO_BASE);
	ecrire_direct("fat:/ds_vdp2_regs.bin", saturn_vdp2_reg, VDP2_REG_TAILLE);
	if (saturn_vdp2_cram)
		ecrire_direct("fat:/ds_vdp2_cram.bin", saturn_vdp2_cram, VDP2_CRAM_TAILLE);
	FILE *f = fopen("fat:/ds_vdp2_vram.bin", "wb");   // 512 Ko, page absente de la réserve = zéros
	if (f) {
		setvbuf(f, NULL, _IONBF, 0);
		static const uint8_t zeros[256];
		for (uint32_t o = 0; o < VDP2_BAS_TAILLE; o += 0x1000) {
			const uint8_t *p = vdp2_page(o);
			if (p)
				fwrite(p, 1, 0x1000, f);
			else
				for (int k = 0; k < 0x1000 / (int)sizeof zeros; k++)
					fwrite(zeros, 1, sizeof zeros, f);
		}
		fclose(f);
	}
	int32_t c[8];
	vdp2_rendu_compteurs(c);
	ecrire_direct("fat:/ds_compteurs.bin", c, sizeof c);
	ecrire_direct("fat:/ds_mode.bin", mode_cede, sizeof mode_cede);
}
#endif

// État de départ d'une RAM (1 Mo), sauf les pages prêtées (elles portent la réserve VDP2 ; relues à la demande, saturn_page_rendue).
static bool lire(const char *chemin, ram8 *dest, uint32_t base) {
	FILE *f = fopen(chemin, "rb");
	if (!f)
		return false;
	bool ok = true;
	for (uint32_t o = 0; o < TAILLE && ok;) {
		uint32_t n = contigu(base + o, TAILLE - o);
		if (page_pretee((base == LO_BASE ? 256 : 0) + (o >> 12)))
			ok = !fseek(f, o + n, SEEK_SET);
		else
			ok = fread(dest + o, 1, n, f) == n;
#if OPTI_RAM_MOTS
		if (ok && !page_pretee((base == LO_BASE ? 256 : 0) + (o >> 12)))
			ram_permuter(dest + o, n);   // morceau entier (pages de 4 Ko), pages prêtées (réserve VDP2) non touchées
#endif
		o += n;
	}
	fclose(f);
	return ok;
}

bool saturn_init(const char *fichier_hi, const char *fichier_lo) {
	for (int i = 0; i < 2; i++)
		if (fichier_ram_f[i]) {
			fclose(fichier_ram_f[i]);
			fichier_ram_f[i] = NULL;
		}
	fichier_ram[0] = fichier_hi;
	fichier_ram[1] = fichier_lo;
	for (int k = 0; k < 512; k++) {   // reprise (game over) : pages rendues oubliées, relues de l'état de départ au prochain accès
		free(rendues[k]);
		rendues[k] = NULL;
	}
	memset(ecrites, 0, sizeof ecrites);
	saturn_ram_allouer();
	if (!saturn_vdp2_cram)
		saturn_vdp2_cram = calloc(1, VDP2_CRAM_TAILLE);
	if (!SATURN_HI || !SATURN_LO || !saturn_vdp2_cram)
		return false;
	memset(R, 0, sizeof(R));
	T = GBR = PR = MACL = MACH = 0;
	// VDP2 du démarrage (outils/commun/init_jeu.py, Saturn.vdp2) : caractères du cadre du carnet, police... ; absent : vide
	FILE *f = fopen("nitro:/saturn/vdp2.bin", "rb");
	if (f) {
		uint8_t tampon[256];   // vers vdp2.c : seules les pages non nulles prennent de la RAM
		for (uint32_t o = 0; o < VDP2_VRAM_TAILLE; o += sizeof tampon) {
			if (fread(tampon, 1, sizeof tampon, f) != sizeof tampon)
				break;
			for (uint32_t i = 0; i < sizeof tampon; i++)
				vdp2_ecrire(VDP2_VRAM_DEBUT + o + i, tampon[i], 1);
		}
		fseek(f, VDP2_VRAM_TAILLE, SEEK_SET);
		fread(saturn_vdp2_cram, 1, VDP2_CRAM_TAILLE, f);
		fclose(f);
	}
#if OPTI_RAM_MOTS && PERF
	if (lire(fichier_hi, SATURN_HI, HI_BASE) && lire(fichier_lo, SATURN_LO, LO_BASE)) {
		saturn_ram_autotest();
		return true;
	}
	return false;
#else
	return lire(fichier_hi, SATURN_HI, HI_BASE) && lire(fichier_lo, SATURN_LO, LO_BASE);
#endif
}

ram8 *saturn_bloc(uint32_t a, uint32_t n) {
	if ((a & 0xF0000000u) == 0x40000000u || !n)
		return NULL;
	a &= 0x0FFFFFFFu;
	if (a - HI_BASE < TAILLE && n <= TAILLE - (a - HI_BASE))
		return sans_pretee(a, n) ? SATURN_HI + (a - HI_BASE) : NULL;
	if (a - LO_BASE < TAILLE && n <= TAILLE - (a - LO_BASE))
		return sans_pretee(a, n) ? SATURN_LO + (a - LO_BASE) : NULL;
#if !OPTI_RAM_MOTS   // F3b : registres VDP2 en ordre Saturn, pas de pointeur (les appelants ont leur chemin par rd* / wr*)
	if (a - VDP2_REG < VDP2_REG_TAILLE && n <= VDP2_REG_TAILLE - (a - VDP2_REG))
		return saturn_vdp2_reg + (a - VDP2_REG);
#endif
	return NULL;
}

bool saturn_copier(uint32_t dst, uint32_t src, uint32_t n) {
	const ram8 *s = saturn_bloc(src, n);
	if (!s)
		return false;
	ram8 *d = saturn_bloc(dst, n);
	if (d) {
		if (s < d + n && d < s + n)   // recouvrement : la copie octet par octet vers l'avant ne vaut pas memcpy
			return false;
#if OPTI_RAM_MOTS
		// F3b : mêmes restes modulo 4 des deux côtés (sinon la copie habituelle de l'appelant) : bords octet par octet, mots entiers
		// au milieu (un mot hôte = les 4 mêmes octets Saturn des deux côtés). Sans recouvrement : l'ordre ne change rien.
		if (((uintptr_t)s ^ (uintptr_t)d) & 3u)
			return false;
		for (; n && ((uintptr_t)s & 3u); n--)
			RAM_O8(d++) = RAM_O8(s++);
		memcpy(d, s, n & ~3u);
		for (uint32_t i = n & ~3u; i < n; i++)
			RAM_O8(d + i) = RAM_O8(s + i);
#else
		memcpy(d, s, n);
#endif
		return true;
	}
	uint32_t o = (dst & 0x0FFFFFFFu) - VDP2_BAS;
	if ((dst & 0xF0000000u) != 0x40000000u && o < VDP2_BAS_TAILLE && n <= VDP2_BAS_TAILLE - o) {
		vdp2_copier(o, s, n);
		return true;
	}
	o = (dst & 0x0FFFFFFFu) - VDP2_CRAM;   // DMA vers la CRAM (512 octets à chaque image, 0x060125C8)
	if (vdp2_cram(dst) && n <= VDP2_CRAM_TAILLE - o) {
		vdp2_cram_copier(o, s, n);
		return true;
	}
	return false;
}

// --- Services rendus par la DS à la place de routines liées au matériel Saturn (liste SERVICES de generer_saturn_c.py) ---

uint32_t saturn_module_n, saturn_module_base, saturn_module_taille;

// Fichier n lu en d (taille lu) : module de code traduit -> il devient le module chargé ; sinon, s'il recouvre le module chargé,
// celui-ci n'est plus en mémoire.
static void saturn_module_lu(uint32_t n, uint32_t d, uint32_t lu) {
	if (lu && module_traduit(n)) {
		if (!module_charger(n)) {   // zone du module : ROM (modules.c)
			saturn_module_n = saturn_module_base = saturn_module_taille = 0;
			return;
		}
		saturn_module_n = n;
		saturn_module_base = d;
		saturn_module_taille = lu;
	} else if (saturn_module_taille && d < saturn_module_base + saturn_module_taille && saturn_module_base < d + lu) {
		saturn_module_n = saturn_module_base = saturn_module_taille = 0;
	}
}

// Lit PROGRAM.n (fichiers du disque copiés dans nitro:/disque par construire.sh) à l'adresse Saturn `dest`. Renvoie la taille lue.
// Lecture asynchrone du GFS (0x06002FD4, préchargement de la carte voisine par 0x0601C05E) : le fichier est ouvert, puis lu
// par tranches à chaque interrogation du lecteur (0x0600309C, vecteur 0x06002044), comme le serveur GFS de la Saturn qui avance
// pendant que le jeu tourne : la boucle d'image l'interroge une fois par image (docs/decompilation.md §5), l'entrée de salle en boucle
// jusqu'à la fin (0x0600DBBE) si la carte n'est pas encore lue. Annulée par 0x060031B4 (vecteur 0x06002048).
// Tranche = débit du lecteur CD double vitesse de la Saturn (2 x 150 Ko/s) sur une image de logique (30 par seconde).
#define LECTURE_TRANCHE (2u * 153600u / 30u)
static struct {
	FILE *f;
	uint32_t n, d, lu, taille;
} lecture;

// Préchargement d'une carte voisine en RAM basse (0x0601C05E : 0x06002FD4 avec r5 = 0x00200000) : noté, pas lu.
// Sur Saturn le lecteur CD lit seul, sans le processeur ; la DS lit avec le processeur (~4 ms par tranche de 10 Ko). Deux portes
// proches vers deux cartes (016_01 : cartes 5 et 37) font alterner le préchargement sans fin (une seule place, 0x060FDC52) :
// 7 ms par image mesurés (mesure par routine, 016_01). La carte notée est lue en entier quand l'entrée de salle attend le lecteur
// (0x0600DBBE : *0x060FDD44 != 0 et *0x060FDC54 = 0, voir 0x0600309C), derrière le fondu ; oubliée par 0x060031B4 ou par une
// autre lecture vers la RAM basse. docs/chargeur_de_salle.md §9.
#define PRECHARGE_DEST 0x00200000u
#define PRECHARGE_FIN 0x00260000u    // fichiers des cartes : 391 170 o, jusqu'à 0x25F802 ; zone à la demande 0x260000 ensuite
// Seulement le préchargement des portes (portes_table, routines_ds.c, pose saturn_precharge_porte) : l'opcode de script 0x0601B16C
// lance aussi une lecture vers 0x00200000, lue comme avant.
static uint32_t precharge_n, precharge_d;   // precharge_d = 0 : rien de noté
bool saturn_precharge_porte;

static uint32_t lire_fichier(uint32_t n, uint32_t dest);

// Fichiers des cartes (PROGRAM.008-107, 391 170 o sur le disque) : l'image des textures (octets 0x800-0x40000, 254 Ko) ne sert sur
// Saturn qu'à l'échange avec la VRAM VDP1 (0x0600D7E4, *0x06002022 = 1 dans l'état de départ et les 109 dumps), qui sur DS rend des
// zéros à la RAM basse ; la DS prend les pixels dans salles.pak. Elle n'est pas dans la ROM (construire.sh : 100 x 254 Ko,
// -24,8 Mo) : le fichier de nitro:/disque garde les octets 0-0x7FF puis 0x40000-fin, et toute lecture d'une carte (synchrone ou
// asynchrone) rend des zéros à la place de l'image. RAM du jeu identique après l'entrée en salle [vérifié : rejeu de 0x0600CEF8 +
// 3 images, fichier entier contre fichier sans l'image, 4 entrées et 3 cartes préchargées, 0 octet différent,
// docs/chargeur_de_salle.md §9]. Taille rendue au jeu : celle du fichier du disque.
#define CARTE_IMAGE_DEBUT 0x800u
#define CARTE_IMAGE_FIN 0x40000u
#define CARTE_RETIREE (CARTE_IMAGE_FIN - CARTE_IMAGE_DEBUT)
static bool fichier_carte(uint32_t n) { return n >= 8 && n <= 107; }
static uint32_t lire_en_ram(FILE *f, uint32_t d, uint32_t n);

// n zéros à l'adresse Saturn d (masquée), page prêtée comprise.
static void zeros_en_ram(uint32_t d, uint32_t n) {
	uint32_t o = 0;
	while (o < n) {
		uint32_t k = contigu(d + o, n - o);
		ram8 *p = adresse(d + o, true);
#if OPTI_RAM_MOTS
		if (p) {   // F3b : mots entiers par memset (0 : invariant), bords octet par octet
			uint32_t i = 0;
			for (; i < k && ((uintptr_t)(p + i) & 3u); i++)
				RAM_O8(p + i) = 0;
			memset(p + i, 0, (k - i) & ~3u);
			for (i += (k - i) & ~3u; i < k; i++)
				RAM_O8(p + i) = 0;
		}
#else
		if (p)
			memset(p, 0, k);
#endif
		o += k;
	}
}

// n octets du fichier PROGRAM.fichier à partir de l'octet off du fichier du disque (position du FILE déjà à la place qui
// correspond : lectures dans l'ordre), vers l'adresse d. Carte : zéros pour l'image des textures. Renvoie les octets rendus.
static uint32_t lire_logique(FILE *f, uint32_t fichier, uint32_t d, uint32_t off, uint32_t n) {
	if (!fichier_carte(fichier))
		return lire_en_ram(f, d, n);
	uint32_t fait = 0;
	while (fait < n) {
		const uint32_t o = off + fait;
		uint32_t k = n - fait, r;
		if (o >= CARTE_IMAGE_DEBUT && o < CARTE_IMAGE_FIN) {
			if (k > CARTE_IMAGE_FIN - o)
				k = CARTE_IMAGE_FIN - o;
			zeros_en_ram(d + fait, k);
			r = k;
		} else {
			if (o < CARTE_IMAGE_DEBUT && k > CARTE_IMAGE_DEBUT - o)
				k = CARTE_IMAGE_DEBUT - o;
			r = lire_en_ram(f, d + fait, k);
		}
		fait += r;
		if (r < k)
			break;
	}
	return fait;
}

#if OPTI_RAM_MOTS
// F3b : fread de k octets du fichier vers la RAM en mots à p (adresse quelconque), sans tampon (pile du jeu comptée) : octets de
// tête et de queue (mot partiel) un par un ; mots entiers remis dans l'ordre Saturn, lus en place, puis retournés de nouveau.
// Lecture courte (fin de fichier, erreur) : octets lus en place et suivants inchangés, comme fread. Rend les octets lus, comme fread.
static uint32_t fread_ram(ram8 *p, uint32_t k, FILE *f) {
	uint32_t i = 0;
	for (; i < k && ((uintptr_t)(p + i) & 3u); i++) {
		const int c = fgetc(f);
		if (c == EOF)
			return i;
		RAM_O8(p + i) = (uint8_t)c;
	}
	const uint32_t m = (k - i) & ~3u;
	if (m) {
		ram_mot32 *w = (ram_mot32 *)(p + i);
		ram_permuter(w, m);   // ordre Saturn : les octets que fread n'écrit pas reviennent tels quels
		const uint32_t r = fread(w, 1, m, f);
		ram_permuter(w, m);
		if (r < m)
			return i + r;
		i += m;
	}
	for (; i < k; i++) {
		const int c = fgetc(f);
		if (c == EOF)
			return i;
		RAM_O8(p + i) = (uint8_t)c;
	}
	return k;
}
#define FREAD_RAM(p, k, f) fread_ram(p, k, f)
#else
#define FREAD_RAM(p, k, f) fread(p, 1, k, f)
#endif

// fread de n octets à l'adresse Saturn d (masquée), page prêtée comprise (morceaux d'un seul tenant, contigu).
static uint32_t lire_en_ram(FILE *f, uint32_t d, uint32_t n) {
	PERF_LENT_DEBUT;   // ligne « lent » de perf.txt (perf.h)
	uint32_t lu = 0;
	while (lu < n) {
		uint32_t k = contigu(d + lu, n - lu);
		ram8 *p = adresse(d + lu, true);
		uint32_t r = p ? FREAD_RAM(p, k, f) : 0;
		lu += r;
		if (r < k)
			break;
	}
	PERF_LENT_FIN(L_DISQUE);
	return lu;
}

static FILE *ouvrir_fichier(uint32_t n, uint32_t dest, uint32_t *taille) {
	char chemin[48];
	chemin_numero(chemin, sizeof(chemin), "nitro:/disque/PROGRAM.", n, "");
	uint32_t d0 = dest & 0x0FFFFFFFu;
	PERF_LENT_DEBUT;
	const bool en_ram = d0 - HI_BASE < TAILLE || d0 - LO_BASE < TAILLE;
	FILE *f = en_ram ? fopen(chemin, "rb") : 0;
	PERF_LENT_FIN(L_OUVRIR);
	if (!f) {
		// n° du fichier, cause (fopen en échec / destination hors des RAM Saturn), destination r5, appelant Saturn (PR)
		iprintf("\x1b[3;0HCD %03lu %s %08lX %08lX", (unsigned long)n, en_ram ? "absent" : "hors  ", (unsigned long)dest,
		        (unsigned long)PR);
		return 0;
	}
	uint32_t d = dest & 0x0FFFFFFFu, fin = (d - HI_BASE < TAILLE ? HI_BASE : LO_BASE) + TAILLE;
	fseek(f, 0, SEEK_END);
	long t = ftell(f);
	fseek(f, 0, SEEK_SET);
	if (t > (long)CARTE_IMAGE_DEBUT && fichier_carte(n))   // carte sans l'image des textures : taille du fichier du disque
		t += CARTE_RETIREE;
	*taille = t < 0 ? 0 : (uint32_t)t < fin - d ? (uint32_t)t : fin - d;
	return f;
}

// Lit au plus `max` octets de la lecture en cours ; renvoie true quand elle est finie (fichier fermé, module noté).
static bool lecture_avancer(uint32_t max) {
	if (!lecture.f)
		return true;
	uint32_t n = lecture.taille - lecture.lu < max ? lecture.taille - lecture.lu : max;
	uint32_t lu = n ? lire_logique(lecture.f, lecture.n, lecture.d + lecture.lu, lecture.lu, n) : 0;
	lecture.lu += lu;
	if (lu < n || lecture.lu >= lecture.taille) {
		fclose(lecture.f);
		lecture.f = 0;
		saturn_module_lu(lecture.n, lecture.d, lecture.lu);
		return true;
	}
	return false;
}

static void lecture_annuler(void) {
	if (lecture.f)
		fclose(lecture.f);
	lecture.f = 0;
	precharge_d = 0;
}

void saturn_lecture_finir(void) {   // fenetres.c : portraits de combat
	lecture_avancer(0xFFFFFFFFu);
}

static uint32_t lecture_lancer(uint32_t n, uint32_t dest) {
	if (saturn_precharge_porte && (dest & 0x0FFFFFFFu) == PRECHARGE_DEST) {   // noté seulement (r0 non lu par 0x0601C05E)
		precharge_n = n;
		precharge_d = PRECHARGE_DEST;
		return 0;
	}
	if ((dest & 0x0FFFFFFFu) - PRECHARGE_DEST < PRECHARGE_FIN - PRECHARGE_DEST)   // la place de la carte notée va être réécrite
		precharge_d = 0;
	lecture_avancer(0xFFFFFFFFu);   // une lecture à la fois : la précédente est finie d'abord
	if (son_ram_saturn(dest))   // RAM son (musique de la salle, PROGRAM.006 0x2901A8) : lue tout de suite (son.c), lecteur libre
		return son_charger(n, dest);
	lecture.f = ouvrir_fichier(n, dest, &lecture.taille);
	lecture.n = n;
	lecture.d = dest & 0x0FFFFFFFu;
	lecture.lu = 0;
	return lecture.f ? lecture.taille : 0;
}

static uint32_t lire_fichier(uint32_t n, uint32_t dest) {
	lecture_avancer(0xFFFFFFFFu);   // lecture synchrone : le lecteur finit d'abord la lecture en cours
	if ((dest & 0x0FFFFFFFu) - PRECHARGE_DEST < PRECHARGE_FIN - PRECHARGE_DEST)   // la place de la carte notée est réécrite
		precharge_d = 0;
	if (son_ram_saturn(dest))   // RAM son : séquences, table des morceaux courts, banques d'instruments (son.c)
		return son_charger(n, dest);
	uint32_t taille;
	FILE *f = ouvrir_fichier(n, dest, &taille);
	if (!f)
		return 0;
	uint32_t lu = lire_logique(f, n, dest & 0x0FFFFFFFu, 0, taille);   // carte : image des textures en zéros
	fclose(f);
	saturn_module_lu(n, dest & 0x0FFFFFFFu, lu);
	return lu;
}

// --- Coroutine du jeu ---
// Le code du jeu a des boucles d'attente qui font tourner des images complètes jusqu'à un événement (ex. 0x0600DF5C :
// message « Picked up » affiché tant que le jingle joue, 0x0600E1C8 à chaque tour). Il tourne donc sur sa propre pile : la fin
// d'image du jeu (0x0601257C) rend la main à la DS, qui affiche, lit la manette et reprend le jeu à l'image suivante.
void coroutine_echanger(void **sauve_sp, void *nouveau_sp);   // coroutine.s
// Pile de la coroutine du jeu (étagère Saturn : pile SH-2 r15 dans la RAM de travail ; écart 1 de docs/ETAT.md §3).
// Profondeur mesurée (saturn_pile_max, perf.txt) : 2 264 o au plus (parcours d'Aru, début -> 015_01 par le Parallel II) ;
// 1 940 o avec l'explosion du tube à bilanium 013_04 (Parallel I), une fois les jmp @Rn traduits en sauts (SAUT_DYN,
// saturn_rt.h ; avant, chaque commande de l'interpréteur de script 0x06019A1E empilait un cadre : 64 Ko pleins). Taille = plus haut
// point mesuré + une zone de garde de 256 o : si le jeu y écrit, saturn_pile_alerte l'affiche en bas de l'écran (main.c), à remesurer.
// Valeur écrite en clair : outils/diagnostic/carte_memoire.py la relit. docs/ram.md
#define PILE_JEU 2520u
#define PILE_GARDE 256u
static void *sp_hote, *sp_jeu;
static uint8_t *pile_jeu;
static uint32_t regs_jeu[16], t_jeu, gbr_jeu, pr_jeu, macl_jeu, mach_jeu;
static bool dans_jeu, jeu_suspendu;
uint32_t saturn_images;   // images de logique écoulées (30 par seconde)
uint32_t saturn_systeme_entree;
uint32_t saturn_pad;

static void remise_a_zero(void);

static void ceder(void) {   // dans la coroutine : rend la main à la DS jusqu'à l'image suivante
	memcpy(regs_jeu, R, sizeof(R));
#if CAPTURE_RAM
	// ds_mode.bin (gros-boutiste comme la RAM Saturn) : mode système, 1re routine système entrée, carnet ouvert (côté DS), PR, R0-R15
	mode_cede[0] = __builtin_bswap32(saturn_systeme_actif);
	mode_cede[1] = __builtin_bswap32(saturn_systeme_entree);
	mode_cede[2] = __builtin_bswap32(saturn_images);
	mode_cede[3] = __builtin_bswap32(PR);
	for (int i = 0; i < 16; i++)
		mode_cede[4 + i] = __builtin_bswap32(R[i]);
#endif
	t_jeu = T; gbr_jeu = GBR; pr_jeu = PR; macl_jeu = MACL; mach_jeu = MACH;
	jeu_suspendu = true;
	coroutine_echanger(&sp_jeu, sp_hote);
	jeu_suspendu = false;
	// A+B+C+Start tenus (manette 0x060FE764 & 0x0F00) : remise à zéro du jeu, comme l'interruption de fin de retour vertical
	// 0x0600C97A (0x0600C9B8 -> 0x0600CA02 : jmp 0x06002038), active partout sauf au titre (PROGRAM.506 pose ses gestionnaires)
	// [vérifié : désassemblage PROGRAM.002]. DS : A + B + Y + Start.
	if ((saturn_pad & 0x0F00u) == 0x0F00u && !saturn_titre_actif)
		remise_a_zero();
	memcpy(R, regs_jeu, sizeof(R));
	T = t_jeu; GBR = gbr_jeu; PR = pr_jeu; MACL = macl_jeu; MACH = mach_jeu;
}

// Init du jeu 0x0600CAF8 (PROGRAM.002) jusqu'à la boucle d'image 0x0600CB88 : traduite (generer_saturn_c.py, ENTREES_INIT ; arrêt
// en 0x0600CB88, ARRETS), lancée par corps_jeu à partir de l'état pris à son entrée (init_jeu.py). Sur Saturn, la reprise après
// chargement (0x0601E258) repart aussi d'ici : le jeu efface ses scripts et objets en cours.
// Puis la boucle d'image du jeu 0x0600CB88, traduite telle quelle : elle ne revient jamais (changement de salle compris). Chaque
// image se termine par 0x0600D928 -> 0x0601257C, qui rend la main à la DS (docs/decompilation.md §5).
// Redémarrage du jeu après un game over (service 0x0601E258) : la Saturn saute à l'init 0x06002038 -> 0x0600CAF8 sans revenir ;
// la DS recharge l'état de départ et repart d'ici (même pile, celle du jeu).
static jmp_buf redemarrage;

// Fin de Parallel [vérifié : désassemblage, docs/chargeur_de_salle.md « Fin de Parallel »] : les natives 431 (0x0027DB4A, après le
// générique) et 495 (0x0027E2CC) posent les Parallels finis (octet bas de 0x060FE77C |= octet haut), proposent la sauvegarde
// (message 0xC0), puis `jmp 0x0600C0C0` avec r0 = n (1 ou 3). 0x0600C0C0 -> 0x0600C1B6 : r15 = 0x06002000, séquence d'ouverture
// 0x0600C2A0 (absente sur DS), puis 0x0600CAD0 : octet haut de 0x060FE77C = table 0x0600CAE2[n] (0x80 ou 0x10), 0x0600D2DC
// (caches de carte oubliés 0x0600D4CE, arrivée n de la table 0x0600D684 : lit de 042_00) et la fin de l'init (0x0600CB3A).
// La RAM est gardée (pas de rechargement de hi.bin / lo.bin, contrairement au game over). Sans ce service, le saut était un appel
// vide : la native rendait la main, le script la relançait, la sauvegarde était proposée en boucle (Aru).
static int relance = -1;

// Avant un longjmp vers corps_jeu : état d'exécution de la DS remis comme au démarrage du jeu (appels imbriqués abandonnés).
static void abandonner_appels(void) {
	if (credits_actif())
		credits_fin();
	saturn_systeme_actif = false;
	saturn_titre_actif = false;
	saturn_systeme_entree = 0;
	saturn_saut = 0;
}

// Remise à zéro du jeu (0x06002038 -> init 0x0600CAF8, titre) : état de départ rechargé, piste CD coupée, puis corps_jeu.
static void remise_a_zero(void) {
	son_cd_arreter();
	abandonner_appels();
	salle_tampon_perdu = true;
	saturn_init("nitro:/saturn/hi.bin", "nitro:/saturn/lo.bin");
	longjmp(redemarrage, 1);
}

static void corps_jeu(void) {
	setjmp(redemarrage);
	R[15] = 0x060FFF00u;
	if (relance >= 0) {
		R[0] = (uint32_t)relance;
		relance = -1;
		call_static(0x0600CAD0u);   // traduite : octet haut de 0x060FE77C, 0x0600D2DC, puis fin de l'init (0x0600CB3A)
	} else {
		// Son : mise en route du pilote 68000 par PROGRAM.006 (0x290BA0 : SNDOFF / SNDON, poignée de main 0x180 = 0x5490,
		// commande 0). Faite par la Saturn avant 0x0600CAF8 ; l'état de départ (init_jeu.py, sans 68000) l'a vue échouer :
		// 0x291854 = 0. docs/son.md
		if (!rd32(0x00291854u))
			call_static(A(0x00290BA0u));
		call_static(0x0600CAF8u);   // traduite, jusqu'à la boucle d'image
	}
	// Banque de messages du chapitre (0x060FE77C) : chargée par le jeu au début du chapitre (0x0601C660 / 0x0601E2FC) [DS : ici aussi]
	call_static(A(0x0029F70Cu));
	for (;;) {   // 0x0600CB88 ne revient que par une sortie traduite en appel (jmp @r0 vers 0x0600E22C)
		R[15] = 0x060FFF00u;
		call_static(0x0600CB88u);
	}
}

void saturn_image(uint32_t pad) {
	static uint32_t pad_avant;
	saturn_images++;
	saturn_pad = pad;
	wr32(0x060FE764u, pad);   // reprise dans une boucle d'attente du jeu : manette de cette image
	wr32(0x060FE1ACu, pad);
	// Touches enfoncées à cette image (copiées par 0x0600C9A0 de 0x060FE768 vers 0x060FE1B0, lu par les écrans de PROGRAM.004)
	// [supposé : à 0 dans les dumps sauf à l'appui, comme le « push » des manettes Saturn].
	wr32(0x060FE768u, pad & ~pad_avant);
	wr32(0x060FE1B0u, pad & ~pad_avant);
	// Pad analogique (Saturn 3D Control Pad) : -1 = absent, comme sur toutes les captures Ymir (manette standard). Écrits sur Saturn par
	// la lecture SMPC (0x060FE76C/70) puis copiés par 0x0600C97A (0x060FE774/78). Laissés à 0, 0x0600F484 croyait à un pad analogique
	// et 0x0601071E posait l'angle de la caméra de jeu depuis le stick (132/764 au lieu de 72/640, docs/camera.md).
	wr32(0x060FE76Cu, 0xFFFFFFFFu);
	wr32(0x060FE770u, 0xFFFFFFFFu);
	wr32(0x060FE774u, 0xFFFFFFFFu);
	wr32(0x060FE778u, 0xFFFFFFFFu);
	pad_avant = pad;
	if (!pile_jeu) {
		pile_jeu = malloc(PILE_JEU);
		if (!pile_jeu)
			return;
		memset(pile_jeu, 0xA5, PILE_JEU);   // motif : la partie jamais atteinte le garde (saturn_pile_max)
		uint32_t *sp = (uint32_t *)(((uintptr_t)pile_jeu + PILE_JEU) & ~7u) - 11;   // r4-r11 et lr dépilés : sp aligné sur 8
		memset(sp, 0, 11 * sizeof(uint32_t));
		sp[8] = (uint32_t)(uintptr_t)corps_jeu;
		sp_jeu = sp;
	}
	dans_jeu = true;
	coroutine_echanger(&sp_hote, sp_jeu);
	dans_jeu = false;
}

void saturn_attente(uint32_t a) {
	(void)a;
	// Générique : une image du 505 par retour vertical (compteur 0x40 à 60 Hz), le jeu ne rend la main qu'une image sur deux
	// (30 images par seconde, main.c cadence) ; sinon fondus et défilement à demi-vitesse.
	static bool generique_impair;
	if (dans_jeu && !(credits_actif() && (generique_impair = !generique_impair)))
		ceder();
	if (credits_actif())
		credits_image();
	else
		titre_image();
}

// Pile Saturn (r15) pour les routines du jeu appelées par la DS entre deux images (main.c CALL_JEU) : sous celle du jeu suspendu.
// Profondeur maximale atteinte par la pile du jeu depuis le démarrage, en octets (mesure de PILE_JEU, docs/ram.md).
uint32_t saturn_pile_max(void) {
	if (!pile_jeu)
		return 0;
	uint32_t i = 0;
	while (i < PILE_JEU && pile_jeu[i] == 0xA5)
		i++;
	return PILE_JEU - i;
}

// Vrai si le jeu a écrit dans la zone de garde (bas de la pile) : chemin plus profond que la mesure.
bool saturn_pile_alerte(void) {
	if (!pile_jeu)
		return false;
	for (uint32_t i = 0; i < PILE_GARDE; i++)
		if (pile_jeu[i] != 0xA5)
			return true;
	return false;
}

uint32_t saturn_saut;   // saut en attente (SAUT_DYN, saturn_rt.h)

uint32_t saturn_pile_libre(void) {
	return jeu_suspendu ? (regs_jeu[15] - 0x40u) & ~3u : 0x060FFF00u;
}

// Service LZSS de chaque module d'effets de combat (PROGRAM.500-504), 0 sinon (MODULE_FX_LZSS de generer_saturn_c.py).
static uint32_t fx_lzss(uint32_t n) {
	switch (n) {
	case 500: return 0x002602BCu;
	case 501: return 0x00260308u;
	case 502: return 0x002601E4u;
	case 503: return 0x002602F8u;
	case 504: return 0x002602D0u;
	default: return 0;
	}
}

static uint32_t cd_piste_fin;   // vdp2_retours à la fin de la piste CD en cours (0x0600321C), 0 = aucune

// Tirage du jeu 0x060126C8 : graine 0x060FE1D8 = 17 x (graine & 0xFFFF) + 13 (mulu.w). Sur Saturn, les attentes 0x0601257C
// (fin d'image), 0x06012606 et 0x0601261A (retour vertical) bouclent en l'appelant (bsr 0x06012598, 0x0601260A, 0x0601261E) :
// le nombre d'appels suit le temps attendu et mêle la suite. Sans ces appels, les bits bas avancent de 1 par tirage des scripts :
// 4 PNJ errants (script 0A / 17 / 0C, 011_00) tirent chacun toujours la même direction et restent contre leur mur (docs/donnees_jeu.md
// « Tirage »). Les services DS rendent la main sans boucle : le tirage est avancé ici de n appels, en calcul direct.
#define GRAINE 0x060FE1D8u
static void tirage_avancer(uint32_t n) {
	if (!n)
		return;
	// n - 1 appels sur les 16 bits bas (x -> 17x + 13 mod 2^16, composé par carrés), puis le dernier écrit la valeur entière
	uint32_t x = rd32(GRAINE) & 0xFFFFu, a = 17, b = 13, k = n - 1;
	while (k) {
		if (k & 1)
			x = (a * x + b) & 0xFFFFu;
		b = (a * b + b) & 0xFFFFu;
		a = (a * a) & 0xFFFFu;
		k >>= 1;
	}
	wr32(GRAINE, 17u * x + 13u);
}
// Tour de la boucle d'attente 0x0601258E-0x0601259E avec 0x060126C8 : 21 cycles du SH-2 (temps d'émission du manuel SH-2, sans
// attente mémoire : 5 tests, bsr + créneau 3, tirage 10 dont mulu.w / sts macl 3, bra + créneau 3), horloge 28,636 MHz (écran
// 352 points) ; compteur DS (cpuGetTiming) 33,514 MHz.
static uint32_t tirages_pendant(uint32_t ticks_ds) {
	return (uint32_t)((uint64_t)ticks_ds * 28636363u / (33513982ull * 21u));
}

// Accroches de l'entrée de salle 0x0601786C (ACCROCHES_ROUTINE du générateur) : r0 = salle dans la carte, r14 = entrée de la table
// 0x06020348 (8 octets) du seul appelant 0x0600DC74, lus avant ; publiés quand le décor, la grille et les drapeaux sont posés.
static uint32_t entree_salle, entree_r14;
void salle_ram_entree_debut(void) {
	entree_salle = R[0];
	entree_r14 = R[14];
}
void salle_ram_entree_fin(void) {
	salle_ram_globale = (int)((entree_r14 - A(0x06020348u)) / 8);
	salle_ram_salle = (int)entree_salle;
	salle_ram_entrees++;
}

// Projection d'un objet r9 (services 0x06013E7A / 0x06017518). Sur Saturn elles effacent le bit 0x10 de +0xB (objet dessiné), projettent
// le modèle puis, centre dans l'écran, rendent T = 0. Leur appelant, l'affichage des objets 0x06018E1C, est remplacé par objets_afficher
// (routines_ds.c), qui projette avec liste_vdp1.c : ce service ne sert qu'au code traduit de secours (saturn_main.c) ; T = 1.
void saturn_projection_objet(void) {
	wr8(R[9] + 0xB, rd8(R[9] + 0xB) & 0xEF);
	T = 1;
}

// Après la projection du modèle r9 dans l'affichage des objets 0x06018E1C (objets_afficher de routines_ds.c,
// après chaque modèle) : sur Saturn, T = 0 mène à 0x06018E98, qui pose le bit 0x10 de +0xB avant d'écrire les faces. Sur DS
// le bit est posé si la projection du jeu garde l'objet (rendu_objet_a_lecran) : l'opcode de script 0xA4 (0x0601B1E0, « attendre
// d'être à l'écran ») le lit (roses, feux d'artifice).
void saturn_projection_visible(void) {
	if (rendu_objet_a_lecran(R[9]))
		wr8(R[9] + 0xB, rd8(R[9] + 0xB) | 0x10);
}

void saturn_service(uint32_t a) {
	switch (a) {
	case A(0x06002EE8):   // GFS : lire le fichier r4 (n° GFS = PROGRAM.n + 2) en r5, r0 = taille
		R[0] = lire_fichier(R[4] - 2, R[5]);
		return;
	case A(0x06002FD4):   // GFS : lecture asynchrone de r4 en r5 (préchargement de la carte voisine, 0x0601C052) : par tranches
		R[0] = lecture_lancer(R[4] - 2, R[5]);
		return;
	case A(0x06002F90):   // attendre le lecteur, lire r4 en r5 puis y sauter (0x0600328E : jmp @r4)
		if (R[4] == 0x202 || R[4] == 0x215) {   // lecteurs vidéo PROGRAM.512 (native 852 : 081_02, 081_11) et 531 (native 1141 :
			// fin du Parallel V, 023_01_p5 (0311)) : tous deux jouent PROGRAM.513 (fichier 0x203) ; pas traduits, vidéo jouée par
			// video.c (docs/video.md). Le lecteur est lu en 0x06030000 comme sur Saturn (r0 = taille), sans être appelé.
			R[0] = lire_fichier(R[4] - 2, R[5]);
			video_jouer("nitro:/video/513.vid", "nitro:/video/513.cda");
			if (R[4] == 0x215) {   // après 531, la Saturn redémarre au logo puis au titre [testé Aru sur Ymir] : même remise à zéro
				// que 0x06002038
				abandonner_appels();
				salle_tampon_perdu = true;
				saturn_init("nitro:/saturn/hi.bin", "nitro:/saturn/lo.bin");
				longjmp(redemarrage, 1);
			}
			return;
		}
		{
			uint32_t fichier = R[4], dest = R[5], lu = lire_fichier(fichier - 2, dest);
			(void)fichier;
			if (lu) {   // 0x06002FB4 : r4 = r5, jsr 0x0600328E (jmp @r4) : le code lu est appelé (module : call_module)
				R[4] = dest;
				if (fichier == 0x1FC) {   // écran titre PROGRAM.506 (0x0600D342) : ses menus appellent PROGRAM.004 (titre.c)
					titre_bios();
					titre_debut();   // écrans du titre (titre_ecran.c)
					saturn_titre_actif = true;
					call_static(dest);
					saturn_titre_actif = false;
					titre_fin();
				} else
				call_static(dest);
			}
			R[0] = lu;   // 0x06002FC0 : r0 = taille lue
		}
		return;
	case A(0x0600309C):   // état du lecteur : la lecture asynchrone avance d'une tranche ; 1 = libre, 0 = lecture en cours
		// Entrée de salle (0x0600DBBE) : la carte notée est lue maintenant. *0x060FDC54 = 0 au début du chargeur (0x0600DB7E) mais
		// ne repasse à 1 qu'après une carte neuve (0x0600DC5E) : il reste à 0 après un passage dans la même carte (016_00 -> 016_01 :
		// carte relue à chaque image, 52,7 ms par image mesurés). D'où aussi 0x060FDD44 (changement de salle demandé), remis
		// à 0 au début de chaque tour de la boucle 0x0600CB88 et lu par le chargeur (0x0600DAFA).
		if (precharge_d && rd8(0x060FDC54u) == 0 && rd16s(0x060FDD44u) != 0) {
			uint32_t n = precharge_n;
			precharge_d = 0;
			lecture_avancer(0xFFFFFFFFu);
			lire_fichier(n, PRECHARGE_DEST);
		}
		R[0] = lecture_avancer(LECTURE_TRANCHE) ? 1 : 0;
		return;
	case A(0x060031B4):   // annule la lecture en cours (avant une lecture synchrone d'une autre carte, 0x0600DB9C)
		lecture_annuler();
		return;
	// Attentes : T comme en sortie sur Saturn (tst #2 / cmp/eq #0). Sans le return, elles effaçaient le bit 0x10
	// de l'octet r9 + 0xB du cas suivant, r9 quelconque.
	case A(0x06012606):   // attente du début du retour vertical (VDP1 EDSR bit 1 posé : T = 0)
		tirage_avancer(1);   // au moins un tirage : bsr avant le premier test (durée de l'attente inconnue sur DS)
		T = 0;
		return;
	case A(0x0601261A):   // attente de la fin du retour vertical (bit 1 effacé : T = 1)
		tirage_avancer(1);
		T = 1;
		return;
	case A(0x0601263A):   // attente de la fin de la tâche du SH-2 esclave (déjà exécutée par 0x0601262E ; 0x060FE1B8 = 0 : T = 1)
		T = 1;
		return;
	case A(0x06013E7A):   // projection d'un modèle (objet r9) pour la liste VDP1 (0x06018E1C) : faite par liste_vdp1.c (objets_afficher)
	case A(0x06017518):
		saturn_projection_objet();
		return;
	case A(0x060140F4):   // mêmes projections, côté SH-2 esclave (0x06018EF6, fait par lv_esclave)
	case A(0x060176C0):
		T = 1;
		return;
	case A(0x06011500):   // images des sprites (drapeau 0x40 de +0xA) décompressées puis copiées en VRAM VDP1 : sprites.c le fait.
	case A(0x060114FC):   // Même routine, autre entrée (r11 = -1). Gardé : descripteur de l'image (+0x1C) et taille VDP1 (+0x20), lus
		// par les images rémanentes de Garian (0x06027AAC) ; sans eux, copies de taille nulle [vérifié : capture DS ds_REMANENCE]
		for (uint32_t o = 0x060DEF00u; !(rd8(o + 8) & 0x80); o += 0x100) {
			uint32_t b9 = rd8(o + 9), ba = rd8(o + 0xA);
			if ((ba & 0x80) || !(b9 & 0x08) || (b9 & 0x01) || !(ba & 0x40))
				continue;
			wr8(o + 0xA, ba & 0xBF);
			uint32_t e = rd32(o + 0x64);   // entrée de 12 octets de l'image courante, base du fichier en +0x60
			wr32(o + 0x1C, rd32(o + 0x60) + (rd16s(e + 2) & 0x7FFF));
			wr16(o + 0x20, rd16s(e + 6));
		}
		return;
	case 0x002602BC:   // PROGRAM.500-504 (effets des combats : un fichier par combat, Bilan = 501) : LZSS r4 (r6 octets) vers la VRAM
	case 0x00260308:   // VDP1 r5, appelé par 0x2600B0 (slot r10, descripteur r12 : +0 nombre de couleurs, +0xC palette copiée en
	case 0x002601E4:   // *(0x260058 + 4 x slot)) [vérifié : désassemblage 0x2600C2-0x260108 de 500 ; même code décalé dans 501-504].
	case 0x002602F8:   // Pas de VRAM VDP1 sur DS : le flux et la palette sont notés, sprites.c décompresse une image à la demande.
	case 0x002602D0:   // Adresse propre à chaque fichier (MODULE_FX_LZSS de generer_saturn_c.py) : seule celle du module chargé compte.
		// docs/fx_file.md
		if (a == fx_lzss(saturn_module_n))
			sprites_fx_slot(R[10], saturn_module_n, R[5], R[4], R[6], rd32(0x00260058u + 4 * R[10]), rd32(R[12] + 0xC), 2 * rd32(R[12]), 0);
		return;
	case 0x00261F74:   // PROGRAM.445 (feux d'artifice) : copie du tampon de commandes vers la VRAM VDP1 (service_feux.h)
		if (saturn_module_n == 445)
			service_feux_copie();
		return;
	case 0x00261400:   // PROGRAM.497 (roses bleues) : recopie dans la liste VDP1, à la place r4, les commandes de son tampon 0x268304
		// (16 au plus, tant que r4 <= 0x25C07FE0), puis la termine. Pas de VDP1 sur DS : rendu.c les dessine depuis le tampon ; rien
		// d'autre n'est relu (0x0600DA08 reprend r4 sur sa pile). docs/fx_file.md
		if (saturn_module_n == 497) {
			uint32_t n = 0;
			while (n < 16 && R[4] + 32 * n <= 0x25C07FE0u)
				n++;
			rendu_vdp1_src = 0x00268304u;
			rendu_vdp1_nb = n;
		}
		return;
	case 0x002617A4:   // PROGRAM.445 : feux d'artifice (feux.h), notre code à la place de trois routines du module
		if (saturn_module_n == 445)
			feux_deplacer();
		return;
	case 0x00261190:
		if (saturn_module_n == 445)
			feux_projeter();
		return;
	case 0x0026183C:
		if (saturn_module_n == 445)
			feux_polygones();
		return;
	case A(0x060194B4):   // file des effets 0x060E8F00 ajoutée à la liste VDP1 puis vidée (liste_vdp1.c)
		{
#if PERF
			const u32 t = cpuGetTiming();
#endif
			lv_effets();
#if PERF
			perf_liste += cpuGetTiming() - t;
#endif
		}
		return;
	case A(0x0600DDDC):   // tri des commandes VDP1 par clé (fin de 0x0600D962) : liste de la DS (liste_vdp1.c), dessinée par rendu.c
		{
#if PERF
			const u32 t = cpuGetTiming();
#endif
			lv_trier();
#if PERF
			perf_liste += cpuGetTiming() - t;
#endif
		}
		return;
	case A(0x0601257C): { // fin d'image : vide la file de copies DMA (0x060125C8), efface les drapeaux d'image 0x060FE174
		uint32_t r0 = R[0], r1 = R[1], r2 = R[2], r3 = R[3];
		call_static(A(0x060125C8u));
		wr32(0x060FE174u, rd32(0x060FE174u) & 0xFFF8u);
		R[0] = r0; R[1] = r1; R[2] = r2; R[3] = r3;
		if (dans_jeu) {   // fin d'image du jeu (0x0600D928) ou boucle d'attente : image suivante
			uint32_t t = cpuGetTiming();
			ceder();
			tirage_avancer(tirages_pendant(cpuGetTiming() - t));   // tirages de la boucle d'attente Saturn pendant ce temps
		}
		return;
	}
	case A(0x0601262E): { // confie la routine r0 au SH-2 esclave : exécutée ici, tout de suite, sur sa pile (0x06001E00)
		uint32_t f = R[0], r[16], t = T, gbr = GBR, pr = PR, macl = MACL, mach = MACH;
		memcpy(r, R, sizeof(r));
		wr32(0x060FE1B8u, f);
		R[15] = 0x06001E00u;
		call_static(f);
		wr32(0x060FE1B8u, 0);
		memcpy(R, r, sizeof(r));
		T = t; GBR = gbr; PR = pr; MACL = macl; MACH = mach;
		return;
	}
	case A(0x06012666): { // DMA SCU niveau 0 : copie r3 octets de r1 vers r2, puis attente de fin (bit 8 de 0x060FE174)
		// VRAM VDP1 (listes de commandes 0x0600DA08, tables 0x0600DEA0) : pas de VDP1 sur DS, sauf les tables de couleurs (palettes.c,
		// sprites.c) : éclair de couleur des combattants (0x06027DCE, PROGRAM.005 : 16 couleurs éclaircies mises dans la file 0x060126B0
		// vers la table du combattant, 0x25C79000 pour le joueur ; docs/combats.md). Sinon en bloc si possible (CRAM 512 octets et tables
		// VDP2 à chaque image, file 0x060125C8)
		if ((R[2] & 0x0FF00000u) == 0x05C00000u) {
			if (vdp1_lut(R[2]) || vdp1_lut_joueur(R[2]))
				for (uint32_t i = 0; i + 2 <= R[3]; i += 2)
					wr16(R[2] + i, (uint32_t)rd16s(R[1] + i) & 0xFFFFu);
		} else if (!saturn_copier(R[2], R[1], R[3]))
			for (uint32_t i = 0; i < R[3]; i++)
				wr8(R[2] + i, rd8(R[1] + i));
		R[0] = 0x060FE174u;
		R[1] = rd32(0x060FE174u) & 0xFFF7u;
		wr32(0x060FE174u, R[1]);
		return;
	}
	case 0x002922CC:   // tick du système (vecteur *0x00292000 ; r4 = 0 entrée en salle, -1 à chaque image), hors carnet : sa partie
		// VDP2 0x00292858 (registres, tables, module VDP2 de la salle), scripts d'effets et sous-tick de la scène, en mode carnet comme sur
		// Saturn ; fenêtres et messages : dialogue.c (SYSTEME_JEU du générateur).
	{
		uint32_t r4 = R[4];   // 0x2922CC le garde sur la pile pour le sous-tick
		uint32_t h = cpuGetTiming();
		CALL_SYSTEME(0x00292858u);
		// 0x2922E2 : scripts d'effets VDP2 (0x2A3EE0 les pose, 4 emplacements 0x2B8DF4) : 0x2A3FBC avance les étapes et rend 1 si
		// aucun n'est actif (*0x2FB0C1, et alors *0x2FBA08 = 0), 0x2A3E34 exécute les étapes en cours (liste 0x2B81A8). Prologue :
		// éclairs par le décalage de couleur (0x2A7040 -> 0x292E98 : COAR/G/B). 0x293380 (commandes NBG1) reste non appelé.
		CALL_SYSTEME(A(0x002A3FBCu));
		wr8(0x002FB0C1u, R[0]);
		if ((int32_t)R[0] > 0)
			wr32(0x002FBA08u, 0);
		CALL_SYSTEME(A(0x002A3E34u));
		// Fin de 0x2922CC (0x292300) : si (s16)*0x060FDD2C >= 0, sous-tick de la scène, table relative 0x2923A0 indexée par
		// (s8)*0x2FB03C, avec le r4 d'origine. Scène 3 (prologue) : 0x2930BC -> 0x293014 à l'entrée (RBG0 en noms de motifs
		// 2 mots, mer palette 1, ciel palette 2) ; sans lui, mer grise et ciel absent (docs/vdp2.md).
		if ((int32_t)rd16s(0x060FDD2Cu) >= 0) {
			uint32_t t = 0x002923A0u + 2 * rd8s(0x002FB03Cu);
			R[4] = r4;
			CALL_SYSTEME(0x002923A0u + rd16s(t));
		}
		vdp2_temps_jeu += cpuGetTiming() - h;
	}
		return;
	case 0x00292344:   // vecteur *0x00292068, appelé par la boucle d'image (0x0600CC6C, si *0x060FDC50 == 0) : 0x2A3E64 applique les
		// étapes en cours des scripts d'effets VDP2 (2e fonction du nœud, ex. 0x292E98 : COAR/G/B), avance leur compteur et retire
		// les étapes finies (liste 0x2B81A8). Sans lui les éclairs du prologue n'avançaient pas (appel vide).
		CALL_SYSTEME(0x00292344u);
		return;
	case A(0x0601E258):   // reprise de partie (0x0600CF8E, après le rechargement du slot) [vérifié désassemblage hi.bin]
		// Scène 20 (0x060FDCFA) : Parallel 0x060FE77C = 8 puis vecteur 0x00292104, comme sur Saturn. Sinon la Saturn recharge le
		// programme du jeu (GFS 0x1F2 en 0x06030000, saut en 0x06002038) qui repart dans la salle sauvée ; sur DS le moteur est déjà
		// en place : seule la fin (0x0601E30C : 0x060FDDBA = -1 ; son 31 ignoré) est faite, la porte -1 charge la salle (main.c).
		// Scène 37 (combat 37, TRACY en 071_14) [vérifié : désassemblage 0x0601E262-0x0601E2AC] : avant le rechargement, musique 36
		// (*0x290008), morceau 6 de la légende (*0x2920EC = 0x295858, lecture de PROGRAM.514 / 515, service DS) attendu par
		// *0x2920F4 (0x2958D8), puis images du jeu (0x29200C, 0x292010, *0x0600C018 = fin d'image) tant que *0x2920F0 (0x295AD8)
		// rend non nul. Même suite d'appels ici, puis le rechargement commun.
		// Game over (demande d'Aru : comme la Saturn, retour au menu) : 0x0601E258 recharge le programme (PROGRAM.496,
		// GFS 0x1F2) et saute en 0x06002038 -> 0x0600C18A -> 0x0600CAF8 (init complète, puis titre 0x0600D2EA) [vérifié : désassemblage
		// hi.bin]. DS : écran GO.png (images.c), état de départ rechargé (RAM, VDP2 : init_jeu.py), puis l'init du jeu (corps_jeu).
		// Différence : la Saturn relance son init sur sa RAM courante, la DS sur l'état figé à l'entrée de 0x0600CAF8.
		if (rd8(0x060FDCFAu) == 20) {
			wr8(0x060FE77Cu, 8);
			call_static(rd32(0x00292104u));
		} else {
			if (rd8(0x060FDCFAu) == 37) {
				R[4] = 36;
				call_static(rd32(0x00290008u));
				R[4] = 6;
				call_static(rd32(0x002920ECu));
				do
					call_static(rd32(0x002920F4u));
				while (R[0] != 0);
				do {
					call_static(rd32(0x0029200Cu));
					call_static(rd32(0x00292010u));
					call_static(rd32(0x0600C018u));
					call_static(rd32(0x002920F0u));
				} while (R[0] != 0);
			}
			gameover_afficher();
			sprites_vram_perdue();        // l'image du haut a écrasé la banque B (lignes 1024-1791 de la zone des textures)
			salle_tampon_perdu = true;    // salle reconstruite et décor renvoyé dans la zone (main.c)
			saturn_init("nitro:/saturn/hi.bin", "nitro:/saturn/lo.bin");
			longjmp(redemarrage, 1);
		}
		return;
	case A(0x0029F6D4):   // banque de messages du chapitre (0x2A0D90 : bits de 0x060FE77C) ; PROGRAM.004, lecture CD 0x2A0E20
	case A(0x0029F70C): { // idem puis attente de la lecture (0x2A1060) : synchrone sur DS
		static const uint16_t fichiers[4] = {507, 508, 509, 517};   // table 0x0029F6C0 (n° GFS 0x1FD, 0x1FE, 0x1FF, 0x207)
		uint32_t c = rd32(0x060FE77Cu);
		uint32_t n = c & 0x40000000u ? 1 : c & 0x20000000u ? 2 : c & 0x10000000u ? 3 : c & 0x08000000u ? 2 : 0;
		if (rd8(A(0x002B9000u)) != n + 1)   // octet 0 de la banque = son n° + 1
			lire_fichier(fichiers[n], A(0x002B9000u));
		return;
	}
	case A(0x0029F738):   // r4 >= 0 : fichier GFS *(0x29F730 + 4 r4) (0x200 / 0x201 = PROGRAM.510 / 511) lu en 0x2DB004 par 0x2A0DF0 (r0 = 0,
		// -1 si la lecture échoue) ; r4 < 0 ou échec : *0x2DB004 = 0. Appelé hors carnet par les commandes de dialogue 1C / 1D
		// (0x2A5884) : ce 0 fait prendre au portrait suivant sa palette par défaut (0x29E778, table 0x2B61B6) ; sans lui, la couche
		// de sol 0xFF de la salle était lue comme table de palettes (portrait blanc après les roses, dump PORTRAITFLEURS).
		if ((int32_t)R[4] >= 0) {
			R[0] = lire_fichier(rd32(A(0x0029F730u) + 4 * R[4]) - 2, 0x002DB004u) ? 0 : 0xFFFFFFFFu;
			if (!R[0])
				return;
		}
		wr32(0x002DB004u, 0);
		return;
	// Légende des fresques (native 0x27CB74, n = (s8)*(GBR + 61)) : 0x295858 lance la lecture du morceau n (table 0x295820, 8 o :
	// n° GFS, groupe, drapeaux ; GFS 0x204 / 0x205 = PROGRAM.514 / 515) en 0x2B9000 par 0x2A0E20, puis 0x27CB74 boucle sur 0x2958D8
	// tant qu'il rend r0 != 0. Non traduites : appels vides, r0 restait = 0x2958D8 (chargé avant l'appel) -> boucle sans fin, écran
	// figé [vérifié : désassemblage dump LONG AGO + saturn_logique.c]. Lecture synchrone sur DS (0x2A1060 rend déjà 1).
	case A(0x00295858): {   // r4 = n : fichier, *0x2D03E0 = groupe, octet 0x2D03E2 bits 7-6 = drapeaux (0x80 piste CD, 0x40 fondus), état 1
		uint32_t e = A(0x00295820u) + 8 * R[4];
		lire_fichier(rd32(e) - 2, A(0x002B9000u));
		wr16(A(0x002D03E0u), rd16s(e + 4));
		wr8(A(0x002D03E2u), (rd8(A(0x002D03E2u)) & 0x3F) | (rd8(e + 6) & 0xC0));
		wr32(0x002D0028u, 1);
		return;
	}
	case A(0x002958D8):     // lecture finie : *0x2D03E4 = liste (n° d'image, durée) du groupe (*(0x2B9004)[groupe]), état 1, r0 = 0
		wr32(A(0x002D03E4u), rd32(rd32(A(0x002B9004u)) + 4 * (rd16s(A(0x002D03E0u)) & 0xFFFFu)));
		wr32(0x002D0028u, 1);
		R[0] = 0;
		return;
	// Pistes audio du CD (CD-DA) : pas de son sur DS, seulement l'état du lecteur pendant la durée de la piste. L'automate de la
	// légende 0x295930 attend l'état 3 (lecture) à l'état 1 puis sa fin à l'état 3 (drapeau 0x80) ; avec les registres du bloc CD
	// lus à 0, l'état restait 0 : légende bloquée à l'état 1.
	// Vecteur 0x06002034 (PROGRAM.001) : « une manette standard est-elle branchée sur le port r4 ? » (type du périphérique
	// 0x0600BEE8 + 8 r4 : 0, 0x10 ou 0xE0 -> r0 = 1). Port 0 : la pause 0x0600D6D8. Port 1 : 0x0600ECF2 et la manette virtuelle de
	// l'ennemi 0x060240C2, quand 0x060FE77C vaut 0x08xxxxF8 (tous les Parallels finis) : manette 2 -> le 2e joueur joue l'ennemi,
	// sinon l'IA 0x06024B3A. Non traduite, c'était un appel vide qui laissait r0 = 0x06009154 : « branchée » par accident, ennemi
	// immobile. DS : une seule manette (le mini-jeu PROGRAM.495 a son propre pilote SMPC, docs/mini_jeu.md).
	case A(0x06009154):
		R[0] = R[4] == 0;
		return;
	// Vecteur 0x06002030 : r0 = *0x0600BDF4 (GFS initialisé : 1 dans l'état de départ et les 109 dumps). Traduite comme routine du
	// carnet, mais appelée aussi par le combat (0x06024A08, 0x06024A9E, IA 0x06024B3A, 0x060258AC) : hors carnet c'était un appel
	// vide, juste par accident (r0 = l'adresse, non nul comme 1).
	case A(0x06002EDC):
		R[0] = rd32(0x0600BDF4u);
		return;
	// Fin de Parallel (natives 431 et 495 : jmp 0x0600C0C0, r0 = n) : relance dans la partie, RAM gardée (corps_jeu).
	case 0x0600C0C0:
	case 0x0600C1B6:
		abandonner_appels();
		relance = (int)(R[0] & 0xFF);
		longjmp(redemarrage, 1);
	// Remise à zéro du jeu (0x06002038 -> 0x060020EE -> 0x0600C18A -> init 0x0600CAF8, titre) : natives 146 (0x0027BBEE, ex. fin du
	// compte à rebours), 429 (0x0027DB36), 1121 (0x00283D20), A+B+C+Start du générique 505. Comme le game over (0x0601E258), sans
	// l'écran GO : état de départ rechargé puis l'init du jeu (corps_jeu). Avant : appel vide, le script continuait.
	case 0x06002038:
		remise_a_zero();
	case A(0x0600321C):     // vecteur 0x06002040, r4 = piste : entrée r4 + 3 du dossier DS_CDDA (CDDA.002 à CDDA.013), lue de son FAD
		// pendant taille / 2048 - 3 secteurs (0x0600BA5C), à 75 secteurs par seconde. Durées et son du disque choisi (narrations,
		// générique, native 0) : outils/son/exporter_cd.py -> cd_pistes.h, nitro:/cd (son.c, docs/son.md « CD »).
		cd_piste_fin = R[4] < CD_PISTES ? vdp2_retours + cd_secteurs[R[4]] * 60 / 75 : 0;
		son_cd_jouer(R[4]);
		return;
	case A(0x0600319C):     // vecteur 0x0600204C : état du lecteur (octet 0 de la réponse CDC) : 3 = lecture de la piste, 1 = pause
		// (attendu par la native 0x284B8A après une piste)
		son_cd_avancer();
		R[0] = cd_piste_fin && (int32_t)(cd_piste_fin - vdp2_retours) > 0 ? 3 : 1;
		return;
	default:
		if (dialogue_service(a))   // internes de la fenêtre de texte (dialogue.c)
			return;
#if PERF
		{   // temps du système de fenêtres (journal perf.txt) : appels imbriqués comptés une seule fois
			static int prof;
			uint32_t h = prof++ ? 0 : cpuGetTiming();
			bool f = fenetres_service(a);
			if (!--prof && f)
				perf_fenetres += cpuGetTiming() - h;
			if (f)
				return;
		}
#else
		if (fenetres_service(a))   // système de fenêtres hors carnet, aiguillage des fenêtres vers les écrans (fenetres.c)
			return;
#endif
		if (sauvegarde_service(a))   // mémoire de sauvegarde (bibliothèque BUP du BIOS, sauvegarde.c)
			return;
		if (titre_service(a))        // écran titre : BIOS (interruptions), manettes, menu des sauvegardes (titre.c)
			return;
#if PERF
		perf_vide(a);   // mouchard : appels vides vus pendant la partie (perf.txt, ligne « vides »)
#endif
		return;   // routine non traduite (son, VDP...) : appel vide
	}
}

uint32_t vdp2_temps_jeu;

