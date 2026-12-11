// Vérificateur des salles : services de la DS pris par salle.c et salle_ram.c, sans matériel (RAM Saturn de verifier.c).
#include <stdio.h>
#include <string.h>
#include "nds.h"
#include "saturn_rt.h"

uint8_t *saturn_hi, *saturn_lo;
uint32_t saturn_pretees[16];
bool saturn_pretee_bits(uint32_t a) { (void)a; return false; }   // pas de pages prêtées hors DS
uint8_t *saturn_page_rendue(uint32_t a) { (void)a; return 0; }
static const uint8_t *octet(uint32_t a) {
	a &= 0x0FFFFFFFu;
	if (a - 0x06000000u < 0x100000u) return saturn_hi + (a - 0x06000000u);
	if (a - 0x00200000u < 0x100000u && saturn_lo) return saturn_lo + (a - 0x00200000u);
	static const uint8_t zero[4];
	return zero;
}
uint32_t (rd8)(uint32_t a) { return octet(a)[0]; }
uint32_t (rd16s)(uint32_t a) { const uint8_t *p = octet(a); return (uint32_t)(int32_t)(int16_t)(p[0] << 8 | p[1]); }

u32 stub_registre; u16 stub_vcount = 192; vu8 stub_cr; u8 stub_vram[1];
static StubGlob glob; StubGlob *glGlob = &glob;
u32 perf_textures_groupe;
void perf_vram(uint32_t t0, bool palette) { (void)t0; (void)palette; }
uint32_t cpuGetTiming(void) { return 0; }
void DC_FlushRange(const void *a, u32 n) { (void)a; (void)n; }
void module_titre_perdu(void) {}
void palettes_salle(int n, const u16 *base, u16 *d) { (void)n; (void)base; memset(d, 0, 32); }
char *chemin_numero(char *d, uint32_t taille, const char *debut, uint32_t n, const char *fin) {
	snprintf(d, taille, "%s%03u%s", debut, (unsigned)n, fin);
	return d;
}
// Textures libnds : allouées l'une après l'autre, comme sur DS (salle_zone_reserver ; ZONE_HORS_DS lève ensuite la limite).
static u32 suivante, derniere;
static int nom_suivant = 1;
void glGenTextures(int n, int *noms) { for (int i = 0; i < n; i++) noms[i] = nom_suivant++; }
void glBindTexture(int cible, int nom) { (void)cible; (void)nom; }
int glTexImage2D(int c, int e, int type, int l, int h, int p, int param, const void *d) {
	(void)c; (void)e; (void)type; (void)p; (void)param; (void)d;
	derniere = suivante;
	suivante += (8u << l) / 2 * (8u << h);
	return 1;
}
u32 glGetTexParameter(void) { return derniere >> 3; }
void glDeleteTextures(int n, int *noms) { (void)n; (void)noms; }
int glColorTableEXT(int a, int b, int n, int c, int d, const u16 *t) { (void)a; (void)b; (void)n; (void)c; (void)d; (void)t; return 1; }
int glColorSubTableEXT(int a, int b, int n, int c, int d, const u16 *t) { (void)a; (void)b; (void)n; (void)c; (void)d; (void)t; return 1; }
u32 glGetColorTableParameterEXT(int a, int b, int *c) { (void)a; (void)b; *c = 0; return 0; }
