// Mémoire du 68000 du pilote son : RAM son partagée (son_partage.h) et registres du SCSP (scsp_ds.c). docs/son.md
#include "son7.h"

uint32_t D[8], A[8];
uint8_t fZ, fN, fV, fC, fX;
son_partage *son;

// Octet a de la RAM son ; NULL hors des zones gardées (lu 0, écriture perdue) ou dans les registres du SCSP.
static uint8_t *octet(uint32_t a) {
	a &= 0xFFFFFF;
	if (a < SON_BAS_TAILLE)
		return &son->bas[a];
	if (a - SON_INSTR_DEBUT < SON_INSTR_TAILLE)
		return &son->instr[a - SON_INSTR_DEBUT];
	if (a - SON_SEQ_DEBUT < SON_SEQ_TAILLE)
		return &son->seq[a - SON_SEQ_DEBUT];
	if (a - SON_PILE_DEBUT < SON_PILE_TAILLE)
		return &son->pile[a - SON_PILE_DEBUT];
	return 0;
}

static inline bool registre(uint32_t a) { return ((a & 0xFFFFFF) - 0x100000u) < 0x1000u; }

uint32_t p68_lire8_lent(uint32_t a) {
	if (registre(a))
		return scsp_lire(a, 1);
	uint8_t *p = octet(a);
	return p ? *p : 0;
}

uint32_t p68_lire16_lent(uint32_t a) {
	if (registre(a))
		return scsp_lire(a, 2);
	return p68_lire8_lent(a) << 8 | p68_lire8_lent(a + 1);
}

uint32_t p68_lire32_lent(uint32_t a) {
	if (registre(a))
		return scsp_lire(a, 4);
	return p68_lire16_lent(a) << 16 | p68_lire16_lent(a + 2);
}

void p68_ecrire8_lent(uint32_t a, uint32_t v) {
	if (registre(a)) {
		scsp_ecrire(a, v, 1);
		return;
	}
	uint8_t *p = octet(a);
	if (p)
		*p = (uint8_t)v;
}

void p68_ecrire16_lent(uint32_t a, uint32_t v) {
	if (registre(a)) {
		scsp_ecrire(a, v, 2);
		return;
	}
	p68_ecrire8_lent(a, v >> 8);
	p68_ecrire8_lent(a + 1, v);
}

void p68_ecrire32_lent(uint32_t a, uint32_t v) {
	if (registre(a)) {
		scsp_ecrire(a, v, 4);
		return;
	}
	p68_ecrire16_lent(a, v >> 16);
	p68_ecrire16_lent(a + 2, v);
}

void p68_inconnu(uint32_t a) {
	(void)a;   // événement SMDV hors de la table 0x1AA0 (octet 0x80-0xDF) : la Saturn sauterait n'importe où ; ici rien
}
