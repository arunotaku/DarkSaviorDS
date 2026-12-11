// Pilote son 68000 traduit (pilote_son.c, généré par outils/son/m68k_traducteur.py) : registres, drapeaux, mémoire. docs/son.md
#ifndef SON7_H
#define SON7_H

#include <stdint.h>
#include <stdbool.h>
#include "son_partage.h"

extern uint32_t D[8], A[8];
extern uint8_t fZ, fN, fV, fC, fX;
extern son_partage *son;   // RAM son partagée (son_partage.h)

// Registres du SCSP (0x100000-0x100FFF du 68000) : scsp_ds.c
uint32_t scsp_lire(uint32_t a, int taille);
void scsp_ecrire(uint32_t a, uint32_t v, int taille);

uint32_t p68_lire8_lent(uint32_t a);
uint32_t p68_lire16_lent(uint32_t a);
uint32_t p68_lire32_lent(uint32_t a);
void p68_ecrire8_lent(uint32_t a, uint32_t v);
void p68_ecrire16_lent(uint32_t a, uint32_t v);
void p68_ecrire32_lent(uint32_t a, uint32_t v);

// Adresse constante dans la RAM basse (variables du pilote) : en ligne ; sinon fonction (son7.c).
#define P68_BAS(a) (__builtin_constant_p(a) && (a) < SON_BAS_TAILLE - 3)
static inline uint32_t p68_lire8(uint32_t a) {
	return P68_BAS(a) ? son->bas[a] : p68_lire8_lent(a);
}
static inline uint32_t p68_lire16(uint32_t a) {
	return P68_BAS(a) ? (uint32_t)(son->bas[a] << 8 | son->bas[a + 1]) : p68_lire16_lent(a);
}
static inline uint32_t p68_lire32(uint32_t a) {
	return P68_BAS(a) ? ((uint32_t)son->bas[a] << 24 | (uint32_t)son->bas[a + 1] << 16 | (uint32_t)son->bas[a + 2] << 8 | son->bas[a + 3])
	                  : p68_lire32_lent(a);
}
static inline void p68_ecrire8(uint32_t a, uint32_t v) {
	if (P68_BAS(a))
		son->bas[a] = (uint8_t)v;
	else
		p68_ecrire8_lent(a, v);
}
static inline void p68_ecrire16(uint32_t a, uint32_t v) {
	if (P68_BAS(a)) {
		son->bas[a] = (uint8_t)(v >> 8);
		son->bas[a + 1] = (uint8_t)v;
	} else {
		p68_ecrire16_lent(a, v);
	}
}
static inline void p68_ecrire32(uint32_t a, uint32_t v) {
	if (P68_BAS(a)) {
		son->bas[a] = (uint8_t)(v >> 24);
		son->bas[a + 1] = (uint8_t)(v >> 16);
		son->bas[a + 2] = (uint8_t)(v >> 8);
		son->bas[a + 3] = (uint8_t)v;
	} else {
		p68_ecrire32_lent(a, v);
	}
}

void p68_appel(uint32_t a);     // jsr (An) : pilote_son.c
void p68_inconnu(uint32_t a);   // cible de jsr hors des tables : son7.c (rien)
void p68_demarrer(void);        // reset : SP, mise en route 0x066A jusqu'à la boucle
void p68_tour(void);            // un tour de la boucle 0x0A86-0x0B62

// scsp_ds.c
void scsp_init(void);
void scsp_couper(void);                 // tous les canaux DS arrêtés, slots libérés
void scsp_enveloppes(uint32_t ech);     // avance les enveloppes de `ech` échantillons à 44,1 kHz et met à jour les canaux
uint32_t scsp_minuteries(void);         // bits 0x40 / 0x80 en attente (SCIPD)
void scsp_reserver_cd(bool oui);        // canal SON_CANAL_CD retiré au pilote (piste CD) ou rendu

// Matériel (son7.c sur la DS, test_hote.c sur PC)
void canal_jouer(int c, const void *sad, uint16_t pnt, uint32_t len, bool boucle, uint32_t minuterie, int vol, int div, int pan);
void canal_volume(int c, int vol, int div, int pan);
void canal_minuterie(int c, uint32_t minuterie);
void canal_arreter(int c);
bool canal_actif(int c);
void minuterie_programmer(int n, uint32_t compte_44k);   // minuterie SCSP n (0 = A, 1 = B) : expire après `compte_44k` / 44100 s
#define SON_CANAUX 16

#endif
