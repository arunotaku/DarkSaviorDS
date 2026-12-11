@ Échange de pile entre la DS et la coroutine du jeu (saturn_rt.c) : sauve r4-r11 et lr sur la pile courante,
@ range sp dans *r0, passe sur la pile r1 et reprend là où elle avait été quittée.
@ void coroutine_echanger(void **sauve_sp, void *nouveau_sp);
	.arm
	.text
	.align 2
	.global coroutine_echanger
	.type coroutine_echanger, %function
coroutine_echanger:
	push	{r4-r11, lr}
	str	sp, [r0]
	mov	sp, r1
	pop	{r4-r11, pc}
