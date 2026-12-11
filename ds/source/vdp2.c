// Stockage de la VRAM VDP2 (0x25E00000-0x25E7FFFF). docs/vdp2.md
// Rangement fixe, comme la Saturn : chaque page de 4 Ko de la VRAM que le jeu utilise a SA place, donnée une fois au démarrage
// (vdp2_reserver) et écrasée sur place ; aucune page prise ni rendue pendant le jeu, aucun malloc/free après le démarrage.
// Pages qui ont une place = pages non nulles dans au moins un des 87 dumps Ymir hors GAME OVER (audit de l'étagère VDP2 ;
// le GAME OVER est une image sur DS, images.c) : 81 pages.
//   A0 0x00000-0x1EFFF (31) : caractères du RBG0 (module de salle)
//   A1 0x20000 (1) : coefficients ; 0x3F000 (1) : couleur de ligne 0x3FC00, paramètres de rotation 0x3FE00
//   B0 0x40000-0x55FFF (22) : cartes du RBG0
//   B1 0x60000-0x6BFFF (12) : police de départ et caractères des fenêtres ; 0x70000-0x79FFF (10) : caractères NBG1 (modules
//      442/443) ; 0x7C000-0x7FFFF (4) : cartes NBG0 (fenêtres) et NBG1 (éclairs)
// Mémoire : d'abord les 25 pages prêtées par la RAM Saturn (saturn_rt.h, SATURN_PRETEE : code SH-2 jamais lu, choix d'Aru :
// gardées pour l'instant), puis 56 pages du tas (224 Ko).
// Une écriture non nulle dans une page sans place (jamais vue sur Saturn en jeu) est comptée (vdp2_pages_echecs) et se relit à 0.
// Format Saturn conservé tel quel (gros-boutiste, octets) : l'afficheur lit les registres et interprète au rendu, rien n'est
// converti ici (un registre peut être posé après la VRAM).
#include <nds.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "saturn_rt.h"

#define PAGE 0x1000u
#define NB_PAGES (VDP2_BAS_TAILLE / PAGE)   // 128
#define PLACES 81
// Pages qui ont une place, en n° de page Saturn : [début, fin)
static const uint8_t plages[][2] = {
	{0x00, 0x1F},   // A0
	{0x20, 0x21},   // A1 coefficients
	{0x3F, 0x40},   // A1 couleur de ligne, paramètres de rotation
	{0x40, 0x56},   // B0
	{0x60, 0x6C},   // B1 police, fenêtres
	{0x70, 0x7A},   // B1 caractères NBG1
	{0x7C, 0x80},   // B1 cartes NBG0, NBG1
};

static uint8_t *place[NB_PAGES];         // place fixe de chaque page Saturn, NULL = pas de place (se relit à 0)
static uint16_t non_nuls[NB_PAGES];      // octets non nuls de chaque page (0 : vdp2_page rend NULL, comme une page vide)
static int nb_non_nulles;
int vdp2_pages_echecs, vdp2_pages_max;
uint32_t vdp2_pages_sales[(VDP2_BAS_TAILLE / PAGE + 31) / 32];   // page dont un octet a changé depuis le dernier affichage
// Somme pondérée des octets de chaque page, tenue à jour par octet_ecrire : somme[n] = Σ octet[i] x (i + 1) x 0x9E3779B1 (mod 2^32).
// Remplace le hachage de 4 Ko que l'afficheur refaisait pour savoir si une page marquée écrite avait vraiment changé (le jeu passe
// par d'autres valeurs avant de revenir à la même : l'octet marque la page, la somme dit si le contenu est autre). Un octet seul qui
// change change toujours la somme (poids x variation < 2^32 non nul) ; une page à 0 vaut 0.
static uint32_t somme[NB_PAGES];
uint32_t vdp2_page_somme(uint32_t n) { return n < NB_PAGES ? somme[n] : 0; }

bool vdp2_reserver(void) {
	if (place[0])
		return true;
	if (!saturn_ram_allouer())   // RAM Saturn d'abord : elle porte les pages prêtées
		return false;
	uint8_t *tas = malloc((PLACES - SATURN_PRETEES_NB) * PAGE);
	if (!tas)
		return false;
	int k = 0;
	for (unsigned r = 0; r < sizeof plages / sizeof plages[0]; r++)
		for (unsigned n = plages[r][0]; n < plages[r][1]; n++, k++) {
			place[n] = k < SATURN_PRETEES_NB ? saturn_page_pretee(k) : tas + (k - SATURN_PRETEES_NB) * PAGE;
			memset(place[n], 0, PAGE);
		}
	return k == PLACES;
}

int vdp2_pages_utilisees(void) { return nb_non_nulles; }
int vdp2_reserve_pages(void) { return PLACES; }

static uint8_t octet_lire(uint32_t o) {
	const uint8_t *p = place[o / PAGE];
	return p ? p[o % PAGE] : 0;
}

static void octet_ecrire(uint32_t o, uint8_t v) {
	uint32_t n = o / PAGE;
	uint8_t *p = place[n];
	if (!p) {
		if (v)
			vdp2_pages_echecs++;
		return;
	}
	uint8_t *c = &p[o % PAGE];
	if (*c == v)
		return;
	vdp2_pages_sales[n >> 5] |= 1u << (n & 31);   // seulement si l'octet change : une réécriture identique ne coûte rien au rendu
	somme[n] += (uint32_t)(v - *c) * (((o % PAGE) + 1) * 0x9E3779B1u);
	if (!*c) {
		if (!non_nuls[n]++ && ++nb_non_nulles > vdp2_pages_max)
			vdp2_pages_max = nb_non_nulles;
	} else if (!v && !--non_nuls[n])
		nb_non_nulles--;
	*c = v;
}

// Même résultat que octet_ecrire(o + i, src[i]) pour chaque i, mais seuls les octets qui changent passent par octet_ecrire
// (copies de fin d'image du jeu, 0x060125C8 : carte NBG0 des fenêtres réécrite en entier à chaque image).
#if OPTI_RAM_MOTS
// F3b : source en RAM Saturn rangée en mots (saturn_ram.h) : octet src + i lu par RAM_O8 ; comparaison par mots quand les deux
// côtés ont le même alignement (mot de la VRAM, ordre Saturn = mot de la RAM retourné). Mêmes octet_ecrire, même ordre.
void vdp2_copier(uint32_t o, const ram8 *src, uint32_t n) {
	while (n) {
		uint32_t pg = o / PAGE, off = o % PAGE, k = PAGE - off;
		if (k > n)
			k = n;
		const uint8_t *p = place[pg];
		uint32_t i = 0;
		typedef uint32_t __attribute__((may_alias)) mot32;
		const uint8_t *d = p ? p + off : NULL;
		if (d && !(((uintptr_t)d ^ (uintptr_t)src) & 3)) {
			for (; i < k && ((uintptr_t)(d + i) & 3); i++)
				if (d[i] != RAM_O8(src + i))
					octet_ecrire(o + i, RAM_O8(src + i));
			for (; i + 4 <= k; i += 4)
				if (*(const mot32 *)(d + i) != __builtin_bswap32(RAM_L32A(src + i)))
					for (uint32_t j = i; j < i + 4; j++)
						if (d[j] != RAM_O8(src + j))
							octet_ecrire(o + j, RAM_O8(src + j));
		}
		for (; i < k; i++)
			if (p ? p[off + i] != RAM_O8(src + i) : RAM_O8(src + i) != 0)
				octet_ecrire(o + i, RAM_O8(src + i));
		o += k;
		src += k;
		n -= k;
	}
}
#else
void vdp2_copier(uint32_t o, const uint8_t *src, uint32_t n) {
	while (n) {
		uint32_t pg = o / PAGE, off = o % PAGE, k = PAGE - off;
		if (k > n)
			k = n;
		const uint8_t *p = place[pg];
		uint32_t i = 0;
		// Même alignement des deux côtés : comparaison par mots de 32 bits, octet par octet seulement dans un mot qui diffère
		// (mêmes octet_ecrire, dans le même ordre ; la page est écrite en avançant, derrière la comparaison)
		typedef uint32_t __attribute__((may_alias)) mot32;
		const uint8_t *d = p ? p + off : NULL;
		if (d && !(((uintptr_t)d ^ (uintptr_t)src) & 3)) {
			for (; i < k && ((uintptr_t)(d + i) & 3); i++)
				if (d[i] != src[i])
					octet_ecrire(o + i, src[i]);
			for (; i + 4 <= k; i += 4)
				if (*(const mot32 *)(d + i) != *(const mot32 *)(src + i))
					for (uint32_t j = i; j < i + 4; j++)
						if (d[j] != src[j])
							octet_ecrire(o + j, src[j]);
		}
		for (; i < k; i++)
			if (p ? p[off + i] != src[i] : src[i] != 0)
				octet_ecrire(o + i, src[i]);
		o += k;
		src += k;
		n -= k;
	}
}
#endif

// CRAM (saturn_vdp2_cram, 4 Ko, ordre Saturn) : seuls chemins d'écriture du jeu (MATERIEL_ECRIRE, saturn_copier). Un octet qui
// change lève vdp2_cram_changee : l'afficheur (vdp2_rendu.c) sait sans copie de la CRAM s'il doit refaire ses calculs.
bool vdp2_cram_changee = true;   // vrai au démarrage : CRAM lue dans vdp2.bin (saturn_rt.c)

#if OPTI_RAM_MOTS
// F3b : source en mots (saturn_ram.h) : même contenu final que memcmp + memcpy, vdp2_cram_changee levé si un octet change.
void vdp2_cram_copier(uint32_t o, const ram8 *src, uint32_t n) {
	typedef uint32_t __attribute__((may_alias)) mot32;
	uint8_t *d = saturn_vdp2_cram + o;
	bool change = false;
	uint32_t i = 0;
	if (!(((uintptr_t)d ^ (uintptr_t)src) & 3)) {
		for (; i < n && ((uintptr_t)(d + i) & 3); i++)
			if (d[i] != RAM_O8(src + i)) {
				d[i] = RAM_O8(src + i);
				change = true;
			}
		for (; i + 4 <= n; i += 4) {
			const uint32_t v = __builtin_bswap32(RAM_L32A(src + i));
			if (*(mot32 *)(d + i) != v) {
				*(mot32 *)(d + i) = v;
				change = true;
			}
		}
	}
	for (; i < n; i++)
		if (d[i] != RAM_O8(src + i)) {
			d[i] = RAM_O8(src + i);
			change = true;
		}
	if (change)
		vdp2_cram_changee = true;
}
#else
void vdp2_cram_copier(uint32_t o, const uint8_t *src, uint32_t n) {
	if (memcmp(saturn_vdp2_cram + o, src, n)) {
		memcpy(saturn_vdp2_cram + o, src, n);
		vdp2_cram_changee = true;
	}
}
#endif

uint32_t vdp2_lire(uint32_t a, int taille) {
	uint32_t o = (a & 0x0FFFFFFFu) - VDP2_BAS, v = 0;
	if (vdp2_cram(a)) {
		o = (a & 0x0FFFFFFFu) - VDP2_CRAM;
		for (int i = 0; i < taille; i++)
			v = (v << 8) | (o + i < VDP2_CRAM_TAILLE ? saturn_vdp2_cram[o + i] : 0);
		return v;
	}
	for (int i = 0; i < taille; i++)
		v = (v << 8) | octet_lire(o + i);
	return v;
}

void vdp2_ecrire(uint32_t a, uint32_t v, int taille) {
	uint32_t o = (a & 0x0FFFFFFFu) - VDP2_BAS;
	if (vdp2_cram(a)) {
		o = (a & 0x0FFFFFFFu) - VDP2_CRAM;
		for (int i = 0; i < taille && o + i < VDP2_CRAM_TAILLE; i++) {
			uint8_t b = (uint8_t)(v >> (8 * (taille - 1 - i)));
			if (saturn_vdp2_cram[o + i] != b) {
				saturn_vdp2_cram[o + i] = b;
				vdp2_cram_changee = true;
			}
		}
		return;
	}
	for (int i = 0; i < taille; i++)
		octet_ecrire(o + i, (uint8_t)(v >> (8 * (taille - 1 - i))));
}

// Page de 4 Ko (o aligné) pour l'afficheur et le carnet : octets dans l'ordre Saturn ; NULL = page à 0.
const uint8_t *vdp2_page(uint32_t o) {
	if (o >= VDP2_BAS_TAILLE)
		return NULL;
	uint32_t n = o / PAGE;
	return non_nuls[n] ? place[n] : NULL;
}

