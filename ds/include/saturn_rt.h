// Environnement d'exécution des routines SH-2 de Dark Savior traduites en C (outils/traduction/generer_saturn_c.py).
// Modèle : registres globaux, deux fenêtres de RAM Saturn (RAM haute 0x06000000 et basse 0x00200000, 1 Mo chacune),
// accès matériels ignorés. Les appels vers des adresses non traduites (son, VDP...) sont des appels vides.
#ifndef SATURN_RT_H
#define SATURN_RT_H

#include "adresses_disque.h"   // A(0x<adresse USA>) : adresse du disque choisi (généré par construire.sh, outils/commun/adresses.py)
#include "systemes.h"
#include "saturn_ram.h"

#include <stdint.h>
#include <stdbool.h>

extern uint32_t R[16], T, GBR, PR, MACL, MACH;
// RAM haute 0x06000000 et basse 0x00200000 (1 Mo chacune, rangement : saturn_ram.h). Nom changé avec OPTI_RAM_MOTS : un code
// (ou un module) compilé avec l'autre rangement ne se lie pas. Accès par SATURN_HI / SATURN_LO.
#if OPTI_RAM_MOTS
extern ram8 *saturn_mots_hi, *saturn_mots_lo;
#define SATURN_HI saturn_mots_hi
#define SATURN_LO saturn_mots_lo
#else
extern uint8_t *saturn_hi, *saturn_lo;
#define SATURN_HI saturn_hi
#define SATURN_LO saturn_lo
#endif

// Pages prêtées (docs/ram.md) : 25 pages de 4 Ko des programmes résidents (code SH-2 déjà traduit)
// jamais lues ni écrites pendant une mesure d'occupation des pages (partie longue d'Aru). Retirées après le 1er essai : les
// 11 pages 0x2BD000-0x2C0FFF, 0x2C8000-0x2C9FFF, 0x2CB000-0x2CFFFF = banque de messages du chapitre (fichier lu en 0x2B9000 ;
// la mesure ne comptait pas les octets écrits par une lecture de fichier). Leur place dans saturn_hi /
// saturn_lo sert à la réserve VDP2 (vdp2.c). Si le jeu touche une page prêtée, saturn_page_rendue lui donne une page neuve
// remplie depuis hi.bin / lo.bin (même contenu qu'avant : fidèle).
// a : adresse Saturn sans les 4 bits hauts. Écrit en plages pour qu'une adresse constante soit tranchée à la compilation.
#define SP_(a, d, f) ((uint32_t)(a) - (d) < (uint32_t)((f) - (d)))
#define SATURN_PRETEE(a) (SP_(a, 0x06003000u, 0x0600B000u) || SP_(a, 0x0601D000u, 0x0601E000u) || SP_(a, 0x06026000u, 0x06027000u) \
	|| SP_(a, 0x0027C000u, 0x0027E000u) || SP_(a, 0x0027F000u, 0x00281000u) || SP_(a, 0x00282000u, 0x00284000u) \
	|| SP_(a, 0x00289000u, 0x0028A000u) || SP_(a, 0x0028B000u, 0x0028E000u) || SP_(a, 0x0028F000u, 0x00290000u) \
	|| SP_(a, 0x00291000u, 0x00292000u) || SP_(a, 0x0029A000u, 0x0029B000u) || SP_(a, 0x002A1000u, 0x002A3000u))
#define SATURN_PRETEES_NB 25
// Enveloppe des pages prêtées (une comparaison par RAM : le cas courant, hors programmes, ne va pas plus loin).
#define SATURN_PRETEE_ZONE(a) (SP_(a, 0x06003000u, 0x06027000u) || SP_(a, 0x0027C000u, 0x002A3000u))
// Même liste en bits (0-255 : RAM haute, 256-511 : RAM basse), remplie depuis SATURN_PRETEE par saturn_ram_allouer : test des
// adresses calculées.
extern uint32_t saturn_pretees[16];
bool saturn_pretee_bits(uint32_t a);   // a masqué, dans SATURN_PRETEE_ZONE (saturn_rt.c)
static inline bool saturn_pretee(uint32_t a) {
	a &= 0x0FFFFFFFu;
	return SATURN_PRETEE_ZONE(a) && saturn_pretee_bits(a);
}
int saturn_pages_rendues(void);           // nombre de pages prêtées rendues (perf.c)
ram8 *saturn_page_rendue(uint32_t a);   // octet a d'une page prêtée rendue au jeu (créée au besoin) ; NULL si plus de RAM
ram8 *saturn_page_rendue_ecrite(uint32_t a);   // idem pour une écriture : la page est gardée jusqu'au prochain saturn_init
void saturn_pages_alleger(void);          // pages rendues jamais écrites rendues au tas (entrée de salle, main.c)
uint8_t *saturn_page_pretee(int i);        // i-ème page prêtée (0..SATURN_PRETEES_NB-1) : mémoire pour vdp2.c
bool saturn_ram_allouer(void);             // RAM Saturn et liste des pages prêtées (avant vdp2_reserver, puis saturn_init)

// VDP2 gardé pour les écrans du système (carnet, carnet.c) : VRAM 0x25E60000-0x25E7FFFF (caractères 0x3000+ et carte 0x7C000
// de NBG0) et CRAM 0x25F00000 (4 Ko), en ordre Saturn (gros-boutiste). Le reste du VDP2 est ignoré. Cette VRAM est dans
// vdp2.c comme le reste (pages créées à l'écriture).
#define VDP2_VRAM_DEBUT 0x05E60000u
#define VDP2_VRAM_TAILLE 0x20000u
#define VDP2_CRAM 0x05F00000u
#define VDP2_CRAM_TAILLE 0x1000u
// Registres VDP2 (0x25F80000-0x25F8011F) : écrits par le jeu, relus tels quels (aucun effet matériel). Source de l'afficheur VDP2.
#define VDP2_REG 0x05F80000u
#define VDP2_REG_TAILLE 0x120u
extern uint8_t *saturn_vdp2_cram;
// VRAM VDP2 0x25E00000-0x25E7FFFF (banques A0 caractères, A1 coefficients et tables, B0 cartes du RBG0, B1 carnet) : vdp2.c
// (81 pages de 4 Ko à place fixe, données au démarrage : rangement de la Saturn).
#define VDP2_BAS 0x05E00000u
#define VDP2_BAS_TAILLE 0x80000u
uint32_t vdp2_lire(uint32_t a, int taille);
void vdp2_ecrire(uint32_t a, uint32_t v, int taille);
static inline bool vdp2_bas(uint32_t a) { return ((a & 0x0FFFFFFFu) - VDP2_BAS) < VDP2_BAS_TAILLE; }
// CRAM : lue et écrite par vdp2.c (pas de pointeur direct), qui note vdp2_cram_changee quand un octet change.
// Adresses de purge de cache (0x4xxxxxxx) exclues, comme avant (elles n'atteignaient pas la CRAM).
static inline bool vdp2_cram(uint32_t a) {
	return (a & 0xF0000000u) != 0x40000000u && ((a & 0x0FFFFFFFu) - VDP2_CRAM) < VDP2_CRAM_TAILLE;
}
#define VDP2_LIRE(a, t) (vdp2_bas(a) || vdp2_cram(a) ? vdp2_lire(a, t) : 0)
#define VDP2_ECRIRE(a, v, t) do { if (vdp2_bas(a) || vdp2_cram(a)) vdp2_ecrire(a, v, t); } while (0)
extern bool vdp2_cram_changee;   // vdp2.c : un octet de la CRAM a changé (remis à faux par vdp2_rendu_vblank)
void vdp2_cram_copier(uint32_t o, const ram8 *src, uint32_t n);   // vdp2.c : n octets de la RAM Saturn à l'offset o de la CRAM
extern uint8_t saturn_vdp2_reg[VDP2_REG_TAILLE];
void saturn_lecture_finir(void);   // saturn_rt.c : termine la lecture asynchrone du GFS en cours (portraits de combat, fenetres.c)
extern bool saturn_precharge_porte;   // 0x0601C05E (portes_table, routines_ds.c) : préchargement de porte noté, pas lu (saturn_rt.c)
void saturn_ram_exporter(void);   // CAPTURE_RAM (systemes.h) : fat:/ds_wram_hi.bin, ds_wram_lo.bin, ds_vdp2_*.bin, ds_compteurs.bin
void vdp2_copier(uint32_t o, const ram8 *src, uint32_t n);   // vdp2.c : n octets de la RAM Saturn à l'offset o, comme vdp2_ecrire octet par octet
uint32_t vdp2_page_somme(uint32_t n);       // vdp2.c : somme pondérée des octets de la page n (vdp2_rendu.c : le contenu a-t-il changé ?)
const uint8_t *vdp2_page(uint32_t o);        // vdp2.c : page de 4 Ko, octets Saturn, NULL = page à 0 (vdp2_rendu.c, carnet.c)
bool vdp2_reserver(void);                    // vdp2.c : places fixes des pages, au démarrage (main.c)
int vdp2_pages_utilisees(void);             // pages non nulles
int vdp2_reserve_pages(void);              // pages qui ont une place (81)
extern int vdp2_pages_echecs, vdp2_pages_max;   // octets non nuls écrits dans une page sans place, maximum de pages non nulles
extern uint32_t vdp2_pages_sales[(VDP2_BAS_TAILLE / 0x1000 + 31) / 32];
// Temps de la partie VDP2 du tick système (0x00292858) dans la logique, cumulé depuis la dernière remise à 0 (ticks de
// cpuGetTiming, main.c ligne 11).
extern uint32_t vdp2_temps_jeu;
// Palettes VDP1 (VRAM VDP1 0x05C77000-0x05C78FFF) : écritures gardées par palettes.c (palettes animées, docs/fx_palettes.md).
void palettes_lut_ecrire(uint32_t a, uint32_t v, int taille);
static inline bool vdp1_lut(uint32_t a) { return ((a & 0x0FFFFFFFu) - 0x05C77000u) < 0x2000u; }
// Table de couleurs VDP1 du joueur (0x05C79000-0x05C7901F = couleur 0xF200 x 8) : 0x0600EA0A y écrit directement les 16 couleurs
// du combattant joué (Garian ou monstre capturé), sans passer par le miroir 0x060FE7D4 ; gardée par sprites.c (docs/combats.md).
// Lue aussi : le flash du sol 0x0601BE4C la sauve en 0x060FDDC2 avant de la remplir, 0x0601BE68 la remet (docs/sprites.md §6).
void sprites_lut_joueur_ecrire(uint32_t a, uint32_t v, int taille);
uint32_t sprites_lut_joueur_lire(uint32_t a, int taille);
static inline bool vdp1_lut_joueur(uint32_t a) { return ((a & 0x0FFFFFFFu) - 0x05C79000u) < 0x20u; }
// RAM son 0x25A00000-0x25A7FFFF et commande du SMPC 0x2010001F (SNDON / SNDOFF) : son.c, pilote 68000 traduit sur l'ARM7. docs/son.md
#define SON_RAM_SATURN 0x05A00000u
#define SMPC_COMREG 0x0010001Fu
uint32_t son_lire(uint32_t a, int taille);
void son_ecrire(uint32_t a, uint32_t v, int taille);
static inline bool son_ram_saturn(uint32_t a) { return ((a & 0x0FFFFFFFu) - SON_RAM_SATURN) < 0x80000u; }
static inline bool son_materiel(uint32_t a) { return son_ram_saturn(a) || (a & 0x0FFFFFFFu) == SMPC_COMREG; }
#define MATERIEL_LIRE(a, t) (son_ram_saturn(a) ? son_lire(a, t) : vdp1_lut_joueur(a) ? sprites_lut_joueur_lire(a, t) : VDP2_LIRE(a, t))
// Registres DMA du SCU (0x25FE0000-0x25FE005F, niveaux 0 à 2) : transferts faits par titre.c (écran titre PROGRAM.506).
void scu_ecrire(uint32_t a, uint32_t v, int taille);
static inline bool scu_dma(uint32_t a) { return ((a & 0x0FFFFFFFu) - 0x05FE0000u) < 0x60u; }
// VRAM VDP1 pendant le titre (0x25C00000-0x25C7FFFF) : titre_ecran.c
extern bool saturn_titre_actif;
void titre_vdp1_ecrire(uint32_t a, uint32_t v, int taille);
static inline bool vdp1_titre(uint32_t a) { return saturn_titre_actif && ((a & 0x0FFFFFFFu) - 0x05C00000u) < 0x80000u; }
#define MATERIEL_ECRIRE(a, v, t) do { if (son_materiel(a)) son_ecrire(a, v, t); else if (vdp1_titre(a)) titre_vdp1_ecrire(a, v, t); else if (vdp1_lut(a)) palettes_lut_ecrire(a, v, t); else if (vdp1_lut_joueur(a)) sprites_lut_joueur_ecrire(a, v, t); else if (scu_dma(a)) scu_ecrire(a, v, t); else VDP2_ECRIRE(a, v, t); } while (0)
extern bool saturn_systeme_actif;   // carnet ouvert (0x002A0E50 en cours, saturn_logique.c)
extern bool saturn_titre_actif;     // écran titre PROGRAM.506 en cours : les routines du carnet qu'il appelle sont exécutées

// Bloc de n octets contigus en RAM Saturn (haute, basse, CRAM, registres VDP2), octets dans l'ordre Saturn ; NULL si une partie
// est ailleurs (VRAM VDP2, matériel, page prêtée). saturn_rt.c
// OPTI_RAM_MOTS : RAM haute ou basse seulement (rangement en mots, saturn_ram.h) ; registres VDP2 : NULL (ordre Saturn, rd* / wr*).
ram8 *saturn_bloc(uint32_t a, uint32_t n);
#if OPTI_RAM_MOTS
// Copie n octets de la RAM Saturn (rangement en mots) vers un tableau d'octets ordinaire, dans l'ordre Saturn. saturn_rt.c
void ram_vers_octets(uint8_t *d, const ram8 *s, uint32_t n);
// Registres VDP2 (ordre Saturn) : hors du chemin des pointeurs ; adresse purge de cache (0x4xxxxxxx) exclue comme avant.
static inline bool saturn_vdp2_reg_adr(uint32_t a) {
	return (a & 0xF0000000u) != 0x40000000u && (a & 0x0FFFFFFFu) - VDP2_REG < VDP2_REG_TAILLE;
}
#endif
// Comme for (i < n) wr8(dst + i, rd8(src + i)), en bloc : source en RAM (saturn_bloc), destination en RAM ou en VRAM VDP2, sans
// recouvrement. false : rien n'est fait, l'appelant fait la copie habituelle. saturn_rt.c
bool saturn_copier(uint32_t dst, uint32_t src, uint32_t n);

uint32_t rd8(uint32_t a);
uint32_t rd8s(uint32_t a);
uint32_t rd16s(uint32_t a);
uint32_t rd32(uint32_t a);
void wr8(uint32_t a, uint32_t v);
void wr16(uint32_t a, uint32_t v);
void wr32(uint32_t a, uint32_t v);

// Accès en ligne pour tous les fichiers sauf saturn_rt.c : mêmes accès, comportement identique ; une adresse constante est résolue à la
// compilation (diviseur 0xFFFFFF00 et adresses hors RAM : fonctions de saturn_rt.c).
#ifndef SATURN_RT_INTERNE
uint32_t rd32_lent(uint32_t a);
void wr32_lent(uint32_t a, uint32_t v);
// Toujours en ligne : l'adresse constante n'est tranchée qu'une fois la fonction copiée ; laissé au choix de gcc, le
// paramètre ecriture (pages rendues écrites) l'a fait renoncer dans m445 (+580 o, 18 204 > 17 624 de la zone salle).
#define SATURN_EN_LIGNE static inline __attribute__((always_inline))
#if OPTI_RAM_MOTS
// Rangement en mots (saturn_ram.h) : pointeur hôte de l'octet a (RAM haute, basse, page rendue) ; registres VDP2 à part, en ordre
// Saturn. Adresse constante non alignée (jamais vue) : la fonction de saturn_rt.c (repli octet par octet).
SATURN_EN_LIGNE ram8 *saturn_adresse_e(uint32_t a, bool ecriture) {
	if ((a & 0xF0000000u) == 0x40000000u)   // purge de cache du SH-2
		return 0;
	a &= 0x0FFFFFFFu;
	if (SATURN_PRETEE(a))   // adresse constante : tranché à la compilation
		return ecriture ? saturn_page_rendue_ecrite(a) : saturn_page_rendue(a);
	if (a - 0x06000000u < 0x100000u)
		return saturn_mots_hi + (a - 0x06000000u);
	if (a - 0x00200000u < 0x100000u)
		return saturn_mots_lo + (a - 0x00200000u);
	return 0;
}
SATURN_EN_LIGNE ram8 *saturn_adresse(uint32_t a) { return saturn_adresse_e(a, false); }
SATURN_EN_LIGNE uint8_t *saturn_vdp2_reg_p(uint32_t a) { return saturn_vdp2_reg + ((a & 0x0FFFFFFFu) - VDP2_REG); }
SATURN_EN_LIGNE uint32_t rd8_rapide(uint32_t a) {
	ram8 *p = saturn_adresse(a);
	return p ? RAM_O8(p) : saturn_vdp2_reg_adr(a) ? saturn_vdp2_reg_p(a)[0] : MATERIEL_LIRE(a, 1);
}
SATURN_EN_LIGNE uint32_t rd8s_rapide(uint32_t a) { return (uint32_t)(int32_t)(int8_t)rd8_rapide(a); }
SATURN_EN_LIGNE uint32_t rd16s_rapide(uint32_t a) {
	if (a & 1u)
		return (rd16s)(a);
	ram8 *p = saturn_adresse(a);
	if (p)
		return (uint32_t)(int32_t)(int16_t)RAM_L16A(p);
	if (saturn_vdp2_reg_adr(a)) {
		const uint8_t *q = saturn_vdp2_reg_p(a);
		return (uint32_t)(int32_t)(int16_t)((q[0] << 8) | q[1]);
	}
	return (uint32_t)(int32_t)(int16_t)MATERIEL_LIRE(a, 2);
}
SATURN_EN_LIGNE uint32_t rd32_rapide(uint32_t a) {
	if ((a & 0xFFFFFFE0u) == 0xFFFFFF00u || (a & 3u))
		return rd32_lent(a);
	ram8 *p = saturn_adresse(a);
	if (p)
		return RAM_L32A(p);
	if (saturn_vdp2_reg_adr(a)) {
		const uint8_t *q = saturn_vdp2_reg_p(a);
		return ((uint32_t)q[0] << 24) | ((uint32_t)q[1] << 16) | ((uint32_t)q[2] << 8) | q[3];
	}
	return MATERIEL_LIRE(a, 4);
}
SATURN_EN_LIGNE void wr8_rapide(uint32_t a, uint32_t v) {
	ram8 *p = saturn_adresse_e(a, true);
	if (p)
		RAM_O8(p) = (uint8_t)v;
	else if (saturn_vdp2_reg_adr(a))
		saturn_vdp2_reg_p(a)[0] = (uint8_t)v;
	else
		MATERIEL_ECRIRE(a, v, 1);
}
SATURN_EN_LIGNE void wr16_rapide(uint32_t a, uint32_t v) {
	if (a & 1u) {
		(wr16)(a, v);
		return;
	}
	ram8 *p = saturn_adresse_e(a, true);
	if (p) {
		RAM_E16A(p, v);
	} else if (saturn_vdp2_reg_adr(a)) {
		uint8_t *q = saturn_vdp2_reg_p(a);
		q[0] = (uint8_t)(v >> 8);
		q[1] = (uint8_t)v;
	} else {
		MATERIEL_ECRIRE(a, v, 2);
	}
}
SATURN_EN_LIGNE void wr32_rapide(uint32_t a, uint32_t v) {
	if ((a & 0xFFFFFFE0u) == 0xFFFFFF00u || (a & 3u)) {
		wr32_lent(a, v);
		return;
	}
	ram8 *p = saturn_adresse_e(a, true);
	if (p) {
		RAM_E32A(p, v);
	} else if (saturn_vdp2_reg_adr(a)) {
		uint8_t *q = saturn_vdp2_reg_p(a);
		q[0] = (uint8_t)(v >> 24);
		q[1] = (uint8_t)(v >> 16);
		q[2] = (uint8_t)(v >> 8);
		q[3] = (uint8_t)v;
	} else {
		MATERIEL_ECRIRE(a, v, 4);
	}
}
#else
SATURN_EN_LIGNE uint8_t *saturn_adresse_e(uint32_t a, bool ecriture) {
	if ((a & 0xF0000000u) == 0x40000000u)   // purge de cache du SH-2
		return 0;
	a &= 0x0FFFFFFFu;
	if (SATURN_PRETEE(a))   // adresse constante : tranché à la compilation
		return ecriture ? saturn_page_rendue_ecrite(a) : saturn_page_rendue(a);
	if (a - 0x06000000u < 0x100000u)
		return saturn_hi + (a - 0x06000000u);
	if (a - 0x00200000u < 0x100000u)
		return saturn_lo + (a - 0x00200000u);
	if (a - VDP2_REG < VDP2_REG_TAILLE)
		return saturn_vdp2_reg + (a - VDP2_REG);
	return 0;
}
SATURN_EN_LIGNE uint8_t *saturn_adresse(uint32_t a) { return saturn_adresse_e(a, false); }
SATURN_EN_LIGNE uint32_t rd8_rapide(uint32_t a) {
	uint8_t *p = saturn_adresse(a);
	return p ? p[0] : MATERIEL_LIRE(a, 1);
}
SATURN_EN_LIGNE uint32_t rd8s_rapide(uint32_t a) { return (uint32_t)(int32_t)(int8_t)rd8_rapide(a); }
SATURN_EN_LIGNE uint32_t rd16s_rapide(uint32_t a) {   // octet par octet : pas d'hypothèse d'alignement
	uint8_t *p = saturn_adresse(a);
	return p ? (uint32_t)(int32_t)(int16_t)((p[0] << 8) | p[1]) : (uint32_t)(int32_t)(int16_t)MATERIEL_LIRE(a, 2);
}
SATURN_EN_LIGNE uint32_t rd32_rapide(uint32_t a) {
	if ((a & 0xFFFFFFE0u) == 0xFFFFFF00u)
		return rd32_lent(a);
	uint8_t *p = saturn_adresse(a);
	return p ? ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3] : MATERIEL_LIRE(a, 4);
}
SATURN_EN_LIGNE void wr8_rapide(uint32_t a, uint32_t v) {
	uint8_t *p = saturn_adresse_e(a, true);
	if (p)
		p[0] = (uint8_t)v;
	else
		MATERIEL_ECRIRE(a, v, 1);
}
SATURN_EN_LIGNE void wr16_rapide(uint32_t a, uint32_t v) {
	uint8_t *p = saturn_adresse_e(a, true);
	if (p) {
		p[0] = (uint8_t)(v >> 8);
		p[1] = (uint8_t)v;
	} else {
		MATERIEL_ECRIRE(a, v, 2);
	}
}
SATURN_EN_LIGNE void wr32_rapide(uint32_t a, uint32_t v) {
	if ((a & 0xFFFFFFE0u) == 0xFFFFFF00u) {
		wr32_lent(a, v);
		return;
	}
	uint8_t *p = saturn_adresse_e(a, true);
	if (p) {
		p[0] = (uint8_t)(v >> 24);
		p[1] = (uint8_t)(v >> 16);
		p[2] = (uint8_t)(v >> 8);
		p[3] = (uint8_t)v;
	} else {
		MATERIEL_ECRIRE(a, v, 4);
	}
}
#endif
// En ligne seulement pour une adresse constante (résolue à la compilation, quelques instructions) ; adresse calculée : la fonction
// (une copie en ligne partout ferait grossir le code traduit de plusieurs centaines de Ko, la RAM de la DS est comptée).
#define rd8(a) (__builtin_constant_p(a) ? rd8_rapide(a) : rd8(a))
#define rd8s(a) (__builtin_constant_p(a) ? rd8s_rapide(a) : rd8s(a))
#define rd16s(a) (__builtin_constant_p(a) ? rd16s_rapide(a) : rd16s(a))
#define rd32(a) (__builtin_constant_p(a) ? rd32_rapide(a) : rd32(a))
#define wr8(a, v) (__builtin_constant_p(a) ? wr8_rapide(a, v) : wr8(a, v))
#define wr16(a, v) (__builtin_constant_p(a) ? wr16_rapide(a, v) : wr16(a, v))
#define wr32(a, v) (__builtin_constant_p(a) ? wr32_rapide(a, v) : wr32(a, v))
#endif

static inline uint32_t add(uint32_t a, uint32_t b) { return a + b; }
static inline uint32_t sub(uint32_t a, uint32_t b) { return a - b; }
static inline uint32_t and_(uint32_t a, uint32_t b) { return a & b; }
static inline uint32_t or_(uint32_t a, uint32_t b) { return a | b; }
static inline uint32_t xor(uint32_t a, uint32_t b) { return a ^ b; }
static inline uint32_t not_(uint32_t a) { return ~a; }
static inline uint32_t neg(uint32_t a) { return 0u - a; }
static inline uint32_t sx8(uint32_t a) { return (uint32_t)(int32_t)(int8_t)a; }
static inline uint32_t sx16(uint32_t a) { return (uint32_t)(int32_t)(int16_t)a; }
static inline uint32_t zx8(uint32_t a) { return a & 0xFF; }
static inline uint32_t zx16(uint32_t a) { return a & 0xFFFF; }
static inline uint32_t swapb(uint32_t a) { return (a & 0xFFFF0000u) | ((a & 0xFF) << 8) | ((a >> 8) & 0xFF); }
static inline uint32_t swapw(uint32_t a) { return (a << 16) | (a >> 16); }
static inline uint32_t xtrct(uint32_t n, uint32_t m) { return (m << 16) | (n >> 16); }
static inline uint32_t ge_u(uint32_t a, uint32_t b) { return a >= b; }
static inline uint32_t gt_u(uint32_t a, uint32_t b) { return a > b; }
static inline uint32_t ge_s(uint32_t a, uint32_t b) { return (int32_t)a >= (int32_t)b; }
static inline uint32_t gt_s(uint32_t a, uint32_t b) { return (int32_t)a > (int32_t)b; }
static inline uint32_t cmpstr(uint32_t a, uint32_t b) {
	uint32_t x = a ^ b;
	return !((x & 0xFF) && (x & 0xFF00) && (x & 0xFF0000) && (x & 0xFF000000u));
}
static inline uint32_t shl_n(uint32_t a, int n) { return a << n; }
static inline uint32_t shr_n(uint32_t a, int n) { return a >> n; }
static inline uint32_t mulu_w(uint32_t a, uint32_t b) { return (a & 0xFFFF) * (b & 0xFFFF); }
static inline uint32_t muls_w(uint32_t a, uint32_t b) { return (uint32_t)((int32_t)(int16_t)a * (int32_t)(int16_t)b); }
static inline uint32_t mul_l(uint32_t a, uint32_t b) { return a * b; }
static inline uint32_t shll(uint32_t a) { T = a >> 31; return a << 1; }
static inline uint32_t shlr(uint32_t a) { T = a & 1; return a >> 1; }
static inline uint32_t shar(uint32_t a) { T = a & 1; return (uint32_t)((int32_t)a >> 1); }
static inline uint32_t rotl(uint32_t a) { T = a >> 31; return (a << 1) | T; }
static inline uint32_t rotr(uint32_t a) { T = a & 1; return (a >> 1) | (T << 31); }
static inline uint32_t rotcl(uint32_t a) { uint32_t t = T; T = a >> 31; return (a << 1) | t; }
static inline uint32_t rotcr(uint32_t a) { uint32_t t = T; T = a & 1; return (a >> 1) | (t << 31); }
static inline void dmuls(uint32_t a, uint32_t b) {
	int64_t p = (int64_t)(int32_t)a * (int64_t)(int32_t)b;
	MACL = (uint32_t)p;
	MACH = (uint32_t)((uint64_t)p >> 32);
}
static inline void dmulu(uint32_t a, uint32_t b) {
	uint64_t p = (uint64_t)a * (uint64_t)b;
	MACL = (uint32_t)p;
	MACH = (uint32_t)(p >> 32);
}
static inline uint32_t addc(uint32_t a, uint32_t b) {
	uint64_t r = (uint64_t)a + b + T;
	T = (r >> 32) & 1;
	return (uint32_t)r;
}
static inline uint32_t addv(uint32_t a, uint32_t b) {
	int64_t r = (int64_t)(int32_t)a + (int64_t)(int32_t)b;
	T = r > 0x7FFFFFFFLL || r < -0x80000000LL;
	return (uint32_t)r;
}
static inline uint32_t subc(uint32_t a, uint32_t b) {
	int64_t r = (int64_t)a - (int64_t)b - (int64_t)T;
	T = r < 0;
	return (uint32_t)r;
}
static inline uint32_t subv(uint32_t a, uint32_t b) {
	int64_t r = (int64_t)(int32_t)a - (int64_t)(int32_t)b;
	T = r > 0x7FFFFFFFLL || r < -0x80000000LL;
	return (uint32_t)r;
}
static inline uint32_t negc(uint32_t a) {
	int64_t r = -(int64_t)a - (int64_t)T;
	T = r < 0;
	return (uint32_t)r;
}

// Division pas à pas du SH-2 (div0s / div0u / div1, manuel SH-2 : bits M et Q de SR).
extern uint32_t SR_M, SR_Q;
static inline void div0u(void) { SR_M = SR_Q = T = 0; }
static inline void div0s(uint32_t n, uint32_t m) {
	SR_Q = n >> 31;
	SR_M = m >> 31;
	T = SR_Q != SR_M;
}
static inline uint32_t div1(uint32_t n, uint32_t m) {
	uint32_t ancien_q = SR_Q, q = n >> 31, t0, t1;
	n = (n << 1) | T;
	t0 = n;
	if (ancien_q == SR_M) {   // soustraction
		n -= m;
		t1 = n > t0;
	} else {                  // addition
		n += m;
		t1 = n < t0;
	}
	SR_Q = q ^ t1 ^ SR_M;
	T = SR_Q == SR_M;
	return n;
}

// mac.l @Rm+,@Rn+ (le traducteur incrémente Rn et Rm ensuite) : MACH:MACL += [Rn] x [Rm], signés 32 bits, sans saturation (bit S
// de SR jamais posé par le jeu : clrs / sets non traduits). Ex. produit scalaire 0x060348BC du titre.
static inline void mac_l(uint32_t n, uint32_t m) {
	int64_t mac = (int64_t)(((uint64_t)MACH << 32) | MACL) + (int64_t)(int32_t)rd32(n) * (int32_t)rd32(m);
	MACH = (uint32_t)((uint64_t)mac >> 32);
	MACL = (uint32_t)mac;
}

void call_static(uint32_t adresse);
// Module de code de la salle chargé en mémoire (PROGRAM.439+, en 0x00260000 : MODULES_SALLE du générateur) : n° (0 = aucun
// module traduit) et plage d'adresses, prioritaire dans call_static. module_traduit (généré) : le n° a une traduction.
extern uint32_t saturn_module_n, saturn_module_base, saturn_module_taille;
bool module_appeler(uint32_t adresse);   // routine du module chargé (modules.c) ; false si absente
void saturn_service(uint32_t adresse);   // routines liées au matériel Saturn remplacées par la DS (CD, attentes, esclave, DMA)
// Début d'une boucle d'attente d'un module (TITRE_ATTENTES du générateur), sur une variable posée par ses interruptions : la main
// revient à la DS pour une image, puis les interruptions de l'image sont faites (titre.c).
void saturn_attente(uint32_t adresse);
void credits_debut(void);   // générique 505 (ACCROCHES_DS de 0x0027DB28, titre.c)
void credits_fin(void);
#define ATTENTE(a) saturn_attente(a)
extern uint32_t saturn_pad;   // manette Saturn de l'image en cours (saturn_image)
#define CALL(a) call_static(a)
// Appel d'une routine traduite connue (code généré) : direct dans la ROM optimisée, par l'aiguillage sinon (même routine appelée).
// Exceptions (dialogue.c, dialogue_appel) : lettre 0x2A2CF0 (réglages DS de la police de script : contour, écart, espace) et
// défilement du texte 0x2947D0 (instantané : 0x2942B8 et 0x2941C4 sautés pendant celui-ci), point 0x2A1470 et effacement 0x2A12F0
// (reportés dans la VRAM du bas quand c'est le bitmap de la fenêtre de texte). true : appel fait par dialogue.c.
// Adresses constantes : pour toutes les autres routines, le test disparaît à la compilation.
bool dialogue_appel(uint32_t a);
#define DIALOGUE_ACCROCHE(a) ((a) == A(0x002A2CF0u) || (a) == A(0x002947D0u) || (a) == A(0x002942B8u) || (a) == A(0x002941C4u) \
                              || (a) == A(0x002A1470u) || (a) == A(0x002A12F0u))
#define CALL_F(a, f) ((DIALOGUE_ACCROCHE(a) && dialogue_appel(a)) ? (void)0 : f())
#define CALL_DYN(a) call_static(a)
// jmp @Rn du SH-2 : un saut, pas un appel. La routine note la cible et rend la main ; son appelant l'exécute aussitôt
// (call_static toujours, CALL_FS aux appels directs des routines qui sautent : générateur). Même ordre que sur la Saturn, et la pile
// ARM ne grandit plus à chaque saut (Thumb : gcc ne fait pas d'appel terminal ; l'interpréteur de script 0x06019A1E empilait un
// cadre par commande : 64 Ko pleins à l'explosion du tube 013_04, docs/ram.md).
extern uint32_t saturn_saut;   // cible en attente, 0 : aucune
void saturn_sauts(void);       // exécute les sauts en attente (saturn_logique.c)
#define SAUT_DYN(a) (saturn_saut = (a))
#define SAUTS() (saturn_saut ? saturn_sauts() : (void)0)
#define CALL_FS(a, f) (CALL_F(a, f), SAUTS())
// Écran du système ouvert par le reste du jeu (ECRANS_SCRIPT du générateur, ex. sauvegarde à l'oiseau) : en mode carnet.
// Diagnostic (CAPTURE_RAM, fil combats) : 1re routine entrée en mode système par CALL_SYSTEME (0 : aucune), écrite par
// L+R+Select dans fat:/ds_mode.bin avec l'état de la coroutine du jeu au moment où elle a rendu la main (saturn_rt.c).
extern uint32_t saturn_systeme_entree;
#define CALL_SYSTEME(a) do { bool s_ = saturn_systeme_actif; uint32_t e_ = saturn_systeme_entree; \
	saturn_systeme_entree = s_ ? e_ : (a); saturn_systeme_actif = true; call_static(a); \
	saturn_systeme_actif = s_; saturn_systeme_entree = e_; } while (0)

// Sauvegarde instantanée (decompilation/outils/cheats.xml, sauvegarde.c ; ACCROCHES_DS du générateur, docs/sauvegarde.md) :
bool sauvegarde_instantanee_porte(void);                    // 0x0600F484, porte du carnet (X) passée : R demandé et Garian libre
void sauvegarde_instantanee_ouvrir(void);                   // 0x0600F42C avec l'écran des slots 0xA600 (commande 0x14) à la place du carnet
void sauvegarde_instantanee_slot(uint32_t slot);            // 0x2A0ADC (sauver le slot) : marque du slot posée ou effacée
void sauvegarde_instantanee_lieu(uint32_t fenetre, uint32_t slot);   // 0x29D974 : « ? » après le nom du lieu d'un slot marqué
void palettes_fondu_ecrit(uint32_t v);   // 0x0600C8D6 (ACCROCHES_DS) : COA R = G = B que le fondu écrit (palettes.c)
// ACCROCHES_ROUTINE du générateur (autour de la routine, traduite ou à la main) :
void salle_ram_entree_debut(void);       // 0x0601786C, entrée de salle : salle r0 et entrée r14 notées (saturn_rt.c)
void salle_ram_entree_fin(void);         // 0x0601786C finie : la DS construit la salle (main.c)
void rendu_liste_objets_debut(void);     // 0x06018E1C, affichage des objets : focale de la liste de l'image (rendu.c)
bool compte_a_rebours_50hz(void);        // 0x0600D05C du disque européen : faux 1 appel sur 6 (compte à rebours en 50 Hz, main.c)
// Projection d'un objet r9 (services 0x06013E7A / 0x06017518 ; aussi objets_afficher, routines_ds.c) : saturn_rt.c
void saturn_projection_objet(void);
void saturn_projection_visible(void);   // après celle du modèle dans 0x06018E1C : bit 0x10 si à l'écran (saturn_rt.c)
// Composition du NBG0 aiguillée (0x2942B8, ACCROCHES_DS du générateur) : enfants de l'écran du bas masqués pendant 0x2A663C (fenetres.c)
void fenetres_masquer_bas(void);
void fenetres_demasquer_bas(void);
// Triches superSaut et modeClip (decompilation/outils/cheats.xml, main.c ; ACCROCHES_DS du générateur, docs/debug.md « Triches ») : posées
// avant chaque image du jeu d'après la manette DS (L tenu ; L + B tenus pour le saut), toujours fausses si l'option est à « non ».
extern bool triche_saut, triche_clip;
void mode_clip_case(void);                                  // 0x06012168 pour Garian en modeClip : une case du bord avant
// Triche wagonnet (idem) : Y appuyé à cette image du jeu ; 0x0601CA48 (pas du wagonnet de la mine) va au bout des rails de la salle
extern bool triche_wagonnet;
void wagonnet_fin(void);

// --- interface avec la DS ---
bool saturn_init(const char *fichier_hi, const char *fichier_lo);   // charge l'état de départ (capture de la RAM Saturn)
void saturn_image(uint32_t pad);                                    // une image de logique du jeu avec le pad donné (coroutine)
uint32_t saturn_pile_max(void);
bool saturn_pile_alerte(void);                                      // zone de garde de la pile du jeu touchée (écran du bas)                                     // profondeur maximale de la pile du jeu (octets)
uint32_t saturn_pile_libre(void);                                   // r15 pour une routine du jeu appelée hors de la coroutine

#endif
