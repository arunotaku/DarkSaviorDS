// Octets de la RAM Saturn (saturn_hi / saturn_lo, pages rendues, pointeurs de saturn_bloc) lus et écrits par le code DS écrit à la
// main. Rangement choisi par OPTI_RAM_MOTS (systemes.h, F3b, decompilation/recherche_perf/f3b) :
//  - 0 : ordre de la Saturn (gros-boutiste), octet a à l'adresse hôte h(a) ; les macros redonnent le code octet par octet d'avant ;
//  - 1 : mots natifs de la DS (petit-boutiste) : octet a en h(a) ^ 3, demi-mot (a pair) en h(a) ^ 2, mot (a multiple de 4) en h(a).
//    Les bases (malloc, pages rendues) sont alignées sur 4 : le ou exclusif se fait sur le pointeur hôte, et p + k reste l'octet
//    a + k. Un pointeur sur la RAM est un « ram8 * » (type à part : p[k] ou *p ne compilent pas, un accès oublié se voit) ;
//    seules les fonctions de bloc (memcpy, memset, fread, fwrite) l'acceptent encore : à n'employer que sur des mots entiers.
// Lectures et écritures de 16 et 32 bits : RAM_L16 / RAM_L32 / RAM_E16 / RAM_E32 acceptent toute adresse (repli octet par octet,
// même valeur qu'avant : LDR / LDRH non alignés de l'ARMv5 feraient tourner le mot) ; les variantes en A supposent l'alignement.
// Sans dépendance hors de systemes.h : inclus par saturn_rt.h.
#ifndef SATURN_RAM_H
#define SATURN_RAM_H

#include <stdint.h>
#include "systemes.h"

#if OPTI_RAM_MOTS
typedef struct { uint8_t o_; } ram8;   // un octet de la RAM Saturn rangée en mots (accès par RAM_O8 seulement)
_Static_assert(sizeof(ram8) == 1, "ram8 : un octet");
typedef uint16_t __attribute__((may_alias)) ram_mot16;
typedef uint32_t __attribute__((may_alias)) ram_mot32;
#define RAM_P8(p) ((uint8_t *)((uintptr_t)(p) ^ 3u))                 // adresse hôte de l'octet p
#define RAM_O8(p) (*RAM_P8(p))                                        // octet p (lecture ou écriture)
#define RAM_O8_SUIV(p) (*RAM_P8((p)++))                               // octet p, puis p avance (flux : *p++)
#define RAM_L16A(p) ((uint32_t)*(const ram_mot16 *)((uintptr_t)(p) ^ 2u))
#define RAM_L32A(p) ((uint32_t)*(const ram_mot32 *)(uintptr_t)(p))
#define RAM_E16A(p, v) (*(ram_mot16 *)((uintptr_t)(p) ^ 2u) = (uint16_t)(v))
#define RAM_E32A(p, v) (*(ram_mot32 *)(uintptr_t)(p) = (uint32_t)(v))
static inline uint32_t ram_l16(const ram8 *p) {
	return ((uintptr_t)p & 1u) ? (uint32_t)RAM_O8(p) << 8 | RAM_O8(p + 1) : RAM_L16A(p);
}
static inline uint32_t ram_l32(const ram8 *p) {
	return ((uintptr_t)p & 3u) ? (uint32_t)RAM_O8(p) << 24 | (uint32_t)RAM_O8(p + 1) << 16 | (uint32_t)RAM_O8(p + 2) << 8 | RAM_O8(p + 3)
	                           : RAM_L32A(p);
}
static inline void ram_e16(ram8 *p, uint32_t v) {
	if ((uintptr_t)p & 1u) {
		RAM_O8(p) = (uint8_t)(v >> 8);
		RAM_O8(p + 1) = (uint8_t)v;
	} else {
		RAM_E16A(p, v);
	}
}
static inline void ram_e32(ram8 *p, uint32_t v) {
	if ((uintptr_t)p & 3u) {
		RAM_O8(p) = (uint8_t)(v >> 24);
		RAM_O8(p + 1) = (uint8_t)(v >> 16);
		RAM_O8(p + 2) = (uint8_t)(v >> 8);
		RAM_O8(p + 3) = (uint8_t)v;
	} else {
		RAM_E32A(p, v);
	}
}
#define RAM_L16(p) ram_l16(p)
#define RAM_L32(p) ram_l32(p)
#define RAM_E16(p, v) ram_e16(p, v)
#define RAM_E32(p, v) ram_e32(p, v)
#else
typedef uint8_t ram8;
#define RAM_P8(p) ((uint8_t *)(p))
#define RAM_O8(p) (*(uint8_t *)(p))
#define RAM_O8_SUIV(p) (*(p)++)
#define RAM_L16(p) (((const uint8_t *)(p))[0] << 8 | ((const uint8_t *)(p))[1])
#define RAM_L32(p) ((uint32_t)((const uint8_t *)(p))[0] << 24 | (uint32_t)((const uint8_t *)(p))[1] << 16 \
	| (uint32_t)((const uint8_t *)(p))[2] << 8 | ((const uint8_t *)(p))[3])
#define RAM_E16(p, v) do { ((uint8_t *)(p))[0] = (uint8_t)((v) >> 8); ((uint8_t *)(p))[1] = (uint8_t)(v); } while (0)
#define RAM_E32(p, v) do { ((uint8_t *)(p))[0] = (uint8_t)((v) >> 24); ((uint8_t *)(p))[1] = (uint8_t)((v) >> 16); \
	((uint8_t *)(p))[2] = (uint8_t)((v) >> 8); ((uint8_t *)(p))[3] = (uint8_t)(v); } while (0)
#define RAM_L16A(p) RAM_L16(p)
#define RAM_L32A(p) RAM_L32(p)
#define RAM_E16A(p, v) RAM_E16(p, v)
#define RAM_E32A(p, v) RAM_E32(p, v)
#endif
// Pointeur hôte brut d'une zone dont le traitement ne dépend pas du rangement (même opération sur chaque octet, bases et longueurs
// multiples de 4 : memset d'une valeur, boucles d'octets sur des tableaux décalés de multiples de 4).
#define RAM_BRUT(p) ((uint8_t *)(p))

#endif
