// Optimisation feux d'artifice (fond PROGRAM.445 de 011_06 et 056_07) : service DS à la place de la copie d'octets 0x261F74
// (MODULE_SERVICES de outils/traduction/generer_saturn_c.py, appelé par saturn_service de saturn_rt.c). Inclus aussi par le
// vérificateur local outils/diagnostic/verifier_445.py.
// La copie : r6 octets de r5 vers r4, un par un, r14 rangé sur la pile. Seul appel : 0x261E94, à chaque image, qui copie le
// tampon de commandes des bouquets (jusqu'à 514 commandes de 32 octets) vers la VRAM VDP1 0x25C70000. Traduite, elle coûtait
// ~16 000 tours de boucle par image, chacun avec une écriture hors RAM. Pas de VDP1 sur DS (comme le service DMA 0x06012666) :
// la copie vers la VRAM VDP1 note seulement où est le tampon, et rendu.c dessine ces commandes depuis la RAM
// (rendu_vdp1_src / rendu_vdp1_nb). Toute autre destination est copiée. Mêmes registres en sortie et même pile que la copie.
// À inclure après saturn_rt.h (R, T, rd* / wr*, saturn_copier) ou leurs équivalents du vérificateur.
#ifndef SERVICE_FEUX_H
#define SERVICE_FEUX_H

extern uint32_t rendu_vdp1_src, rendu_vdp1_nb;   // rendu.c

static inline void service_feux_copie(void) {
	const uint32_t dst = R[4], src = R[5], n = R[6];
	wr32(R[15] - 4, R[14]);
	if (n) {
		if ((dst & 0x0FF80000u) == 0x05C00000u) {   // VRAM VDP1 (0x25C00000, miroirs compris)
			rendu_vdp1_src = src;
			rendu_vdp1_nb = n / 32;
		} else if (!saturn_copier(dst, src, n)) {
			for (uint32_t i = 0; i < n; i++)
				wr8(dst + i, rd8(src + i));
		}
		R[1] = rd8s(src + n - 1);
	}
	R[0] = dst;
	R[2] = dst;
	R[4] = dst + n;
	R[5] = src + n;
	T = 1;
}

#endif
