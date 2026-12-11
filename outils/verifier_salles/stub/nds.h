// Vérificateur des salles (hors DS) : ce que salle.c et salle_ram.c prennent de libnds, sans matériel.
#ifndef STUB_NDS_H
#define STUB_NDS_H
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef int8_t s8; typedef int16_t s16; typedef int32_t s32;
typedef int64_t s64; typedef uint64_t u64; typedef volatile uint8_t vu8; typedef volatile uint16_t vu16; typedef volatile uint32_t vu32;
extern u32 stub_registre;
extern u16 stub_vcount;
#define REG_VCOUNT stub_vcount
#define GFX_TEX_FORMAT stub_registre
#define GFX_PAL_FORMAT stub_registre
#define TEXTURE_SIZE_8 0
#define TEXTURE_SIZE_16 1
#define TEXTURE_SIZE_32 2
#define TEXTURE_SIZE_64 3
#define TEXTURE_SIZE_128 4
#define TEXTURE_SIZE_256 5
#define TEXTURE_SIZE_512 6
#define TEXTURE_SIZE_1024 7
#define GL_RGB16 3
#define GL_TEXTURE_COLOR0_TRANSPARENT (1 << 29)
#define TEXGEN_TEXCOORD (1 << 30)
extern u8 stub_vram[];
#define VRAM_A ((u16 *)stub_vram)
#define VRAM_F ((u16 *)stub_vram)
extern vu8 stub_cr;
#define VRAM_A_CR stub_cr
#define VRAM_B_CR stub_cr
#define VRAM_F_CR stub_cr
#define VRAM_ENABLE 0x80
#define VRAM_A_LCD 0
#define VRAM_B_LCD 0
#define VRAM_F_LCD 0
#define GL_COLOR_TABLE_FORMAT_EXT 0
typedef struct { int activeTexture; } StubGlob;
extern StubGlob *glGlob;
void glGenTextures(int n, int *noms);
void glBindTexture(int cible, int nom);
int glTexImage2D(int c, int e, int type, int l, int h, int p, int param, const void *d);
u32 glGetTexParameter(void);
void glDeleteTextures(int n, int *noms);
int glColorTableEXT(int a, int b, int n, int c, int d, const u16 *t);
int glColorSubTableEXT(int a, int b, int n, int c, int d, const u16 *t);
u32 glGetColorTableParameterEXT(int a, int b, int *c);
void DC_FlushRange(const void *a, u32 n);
void vramSetBankA(int m); void vramSetBankB(int m);
u32 vramSetPrimaryBanks(int a, int b, int c, int d);
void vramRestorePrimaryBanks(u32 v);
u32 cpuGetTiming(void);

#endif
