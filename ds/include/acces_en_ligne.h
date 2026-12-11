// Accès en ligne à la RAM Saturn (règle « routines chaudes » du générateur, optimisation feux d'artifice) : dans les routines de
// module listées par MODULE_ROUTINES_CHAUDES (outils/traduction/generer_saturn_c.py), rd* / wr* / mac_l deviennent ces versions,
// inclus par ds/modules/m<n>.c. Les deux zones directes les plus servies y sont lues et écrites sans appel : RAM haute
// 0x06027000-0x060FFFFF (pile du jeu) et RAM basse 0x00200000-0x0027BFFF (module lu en 0x260000 et ses tableaux) ; toute autre
// adresse (constante comprise : résolue à la compilation par saturn_rt.h) passe par la fonction habituelle. Mêmes octets lus et
// écrits que rd* / wr* de saturn_rt.c, qui servent ces zones par le même chemin direct (aucune page prêtée dedans).
// Sans appel, chaque accès coûte quelques instructions au lieu d'un appel de saturn_rt.c (Thumb -> ARM en ITCM).
#ifndef ACCES_EN_LIGNE_H
#define ACCES_EN_LIGNE_H

#include "saturn_rt.h"

#define AEL static inline __attribute__((always_inline))
_Static_assert(!SATURN_PRETEE_ZONE(0x06027000u) && !SATURN_PRETEE_ZONE(0x060FFFFFu) && !SATURN_PRETEE_ZONE(0x00200000u)
               && !SATURN_PRETEE_ZONE(0x0027BFFFu), "acces en ligne hors des pages pretees");
AEL uint32_t ael_ror(uint32_t x, unsigned n) { return x >> n | x << (32u - n); }
// a dans la zone et aligné sur 1 << l (l = 1 ou 2) : une comparaison (bits bas non nuls -> valeur hors de la plage)
#define AEL_HI(a, l) (ael_ror((a) - 0x06027000u, l) < (0x000D9000u >> (l)))
#define AEL_LO(a, l) (ael_ror((a) - 0x00200000u, l) < (0x0007C000u >> (l)))
#define AEL_HI8(a) ((a) - 0x06027000u < 0x000D9000u)
#define AEL_LO8(a) ((a) - 0x00200000u < 0x0007C000u)
#define AEL_PHI(a) ((ram8 *)((uintptr_t)SATURN_HI + ((a) - 0x06000000u)))
#define AEL_PLO(a) ((ram8 *)((uintptr_t)SATURN_LO + ((a) - 0x00200000u)))

AEL uint32_t rd8_en_ligne(uint32_t a) {
	if (__builtin_constant_p(a))
		return rd8(a);
	if (AEL_HI8(a))
		return RAM_O8(AEL_PHI(a));
	if (AEL_LO8(a))
		return RAM_O8(AEL_PLO(a));
	return (rd8)(a);
}
AEL uint32_t rd8s_en_ligne(uint32_t a) { return (uint32_t)(int32_t)(int8_t)rd8_en_ligne(a); }
AEL uint32_t rd16s_en_ligne(uint32_t a) {
	if (__builtin_constant_p(a))
		return rd16s(a);
	if (AEL_HI(a, 1))
		return (uint32_t)(int32_t)(int16_t)RAM_L16A(AEL_PHI(a));
	if (AEL_LO(a, 1))
		return (uint32_t)(int32_t)(int16_t)RAM_L16A(AEL_PLO(a));
	return (rd16s)(a);
}
AEL uint32_t rd32_en_ligne(uint32_t a) {
	if (__builtin_constant_p(a))
		return rd32(a);
	if (AEL_HI(a, 2))
		return RAM_L32A(AEL_PHI(a));
	if (AEL_LO(a, 2))
		return RAM_L32A(AEL_PLO(a));
	return (rd32)(a);
}
AEL void wr8_en_ligne(uint32_t a, uint32_t v) {
	if (__builtin_constant_p(a))
		wr8(a, v);
	else if (AEL_HI8(a))
		RAM_O8(AEL_PHI(a)) = (uint8_t)v;
	else if (AEL_LO8(a))
		RAM_O8(AEL_PLO(a)) = (uint8_t)v;
	else
		(wr8)(a, v);
}
AEL void wr16_en_ligne(uint32_t a, uint32_t v) {
	if (__builtin_constant_p(a))
		wr16(a, v);
	else if (AEL_HI(a, 1))
		RAM_E16A(AEL_PHI(a), v);
	else if (AEL_LO(a, 1))
		RAM_E16A(AEL_PLO(a), v);
	else
		(wr16)(a, v);
}
AEL void wr32_en_ligne(uint32_t a, uint32_t v) {
	if (__builtin_constant_p(a))
		wr32(a, v);
	else if (AEL_HI(a, 2))
		RAM_E32A(AEL_PHI(a), v);
	else if (AEL_LO(a, 2))
		RAM_E32A(AEL_PLO(a), v);
	else
		(wr32)(a, v);
}
// mac.l @Rm+,@Rn+ : comme mac_l (saturn_rt.h), lectures en ligne et toujours en ligne (gcc en faisait un appel dans m445)
AEL void mac_l_en_ligne(uint32_t n, uint32_t m) {
	int64_t mac = (int64_t)(((uint64_t)MACH << 32) | MACL) + (int64_t)(int32_t)rd32_en_ligne(n) * (int32_t)rd32_en_ligne(m);
	MACH = (uint32_t)((uint64_t)mac >> 32);
	MACL = (uint32_t)mac;
}

#endif
