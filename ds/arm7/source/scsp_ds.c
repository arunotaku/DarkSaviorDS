// SCSP de la Saturn rendu par les 16 canaux de la DS (ARM7). Le pilote 68000 traduit écrit les registres des 32 slots comme sur la
// Saturn ; ici : départ / arrêt de note (KYONB / KYONEX), adresse et boucle de l'échantillon (table son_echantillon de la banque
// convertie), hauteur (OCT / FNS -> minuterie du canal), enveloppe ADSR (AR, D1R, DL, D2R, RR, KRS) calculée par logiciel, niveau
// (TL, DISDL, MVOL) et panoramique (DIPAN). Minuteries A et B du SCSP (0x100418 / 0x10041A, SCIPD 0x100420, SCIRE 0x100422).
// Non rendus : LFO (le pilote le remet toujours à zéro, 0x17B6 [vérifié listing]), modulation, DSP d'effets (réverbération).
// Lois d'enveloppe et durées : celles de l'émulateur MAME (scsp.cpp) [supposé fidèle : pas de mesure sur la console].
// docs/son.md
#include <string.h>
#include "son7.h"

// Durées des enveloppes (MAME scsp.cpp : ARTimes / DRTimes en ms) converties en pas par échantillon à 44,1 kHz, niveau sur 10 bits
// << 16 (1023 = plein volume) : pas = 1023 x 1000 / (44100 x durée) x 65536. Taux 0 et 1 : infini.
static const uint32_t TAB_AR[64] = {0, 0, 187, 220, 253, 316, 380, 447, 506, 633, 760, 894, 1013, 1266, 1520, 1767, 2000, 2533, 3040, 3535, 4000, 5067, 6081, 6910, 8001, 10135, 11694, 13820, 16002, 20003, 24131, 27641, 32345, 40006, 49040, 56305, 63344, 80013, 101350, 116942, 126688, 161729, 192437, 223567, 253376, 323458, 400067, 447134, 506752, 633440, 760128, 844587, 950160, 1169428, 1382051, 1634684, 1788537, 2338856, 2868409, 3455129, 3800642, 4343591, 67108864, 67108864};
static const uint32_t TAB_DR[64] = {0, 0, 12, 15, 17, 21, 25, 29, 34, 42, 51, 60, 68, 85, 102, 119, 136, 170, 205, 241, 276, 345, 410, 475, 542, 691, 844, 950, 1085, 1382, 1652, 1924, 2203, 2764, 3304, 3898, 4471, 5630, 6609, 7601, 8942, 10858, 13820, 15512, 17885, 22356, 26671, 31025, 35354, 44713, 54294, 60810, 69102, 84458, 108589, 126688, 138205, 178853, 214120, 249222, 281529, 353548, 422293, 490405};
// Atténuation en unités de 3/32 dB (celle de l'enveloppe du SCSP) : 64 unités = 6 dB = moitié. TAB_VOL[f] = 127 x 2^(-f/64).
static const uint8_t TAB_VOL[64] = {127, 126, 124, 123, 122, 120, 119, 118, 116, 115, 114, 113, 112, 110, 109, 108, 107, 106, 105, 103, 102, 101, 100, 99, 98, 97, 96, 95, 94, 93, 92, 91, 90, 89, 88, 87, 86, 85, 84, 83, 82, 81, 81, 80, 79, 78, 77, 76, 76, 75, 74, 73, 72, 72, 71, 70, 69, 69, 68, 67, 66, 66, 65, 64};
// DIPAN (5 bits) : côté atténué de (DIPAN & 15) x 3 dB (15 = coupé) ; bit 4 = côté gauche [supposé, d'après MAME].
// Panoramique DS (0 gauche, 64 centre, 127 droite) donnant le même rapport gauche / droite, et gain à rendre (unités ci-dessus) :
// la DS partage le volume entre les deux côtés, le SCSP garde le côté fort à plein volume.
static const uint8_t TAB_PAN[32] = {64, 53, 43, 33, 26, 19, 14, 10, 8, 5, 4, 3, 2, 1, 1, 0, 64, 75, 85, 95, 102, 109, 114, 118, 120, 123, 124, 125, 126, 127, 127, 127};
static const uint8_t TAB_PAN_GAIN[32] = {64, 49, 37, 28, 21, 15, 11, 8, 6, 4, 3, 2, 1, 1, 1, 0, 64, 49, 37, 28, 21, 15, 11, 8, 6, 4, 3, 2, 1, 1, 1, 0};

enum { EG_ATTAQUE, EG_DECLIN1, EG_DECLIN2, EG_RELACHE };
#define EG_MAX (0x3FF << 16)

typedef struct {
	uint8_t etat;
	int8_t canal;          // canal DS, -1 = aucun
	int32_t niveau;        // 0 .. EG_MAX (MAME : volume de l'enveloppe)
	uint32_t ar, d1r, d2r, rr;
	uint8_t dl, tenue;
	const son_echantillon *e;
} slot_t;

static slot_t slots[32];
static int8_t proprio[SON_CANAUX];   // slot qui joue sur le canal, -1 = libre
static int canaux = SON_CANAUX;      // canaux du pilote : SON_CANAL_CD (le dernier) retiré pendant une piste CD
static uint16_t reg[0x430 / 2];      // registres 0x100000-0x10042F (lus tels qu'écrits, sauf SCIPD)
static volatile uint32_t attente;    // SCIPD : bits 0x40 (minuterie A) et 0x80 (minuterie B)

#define R(s, o) reg[((s) * 0x20 + (o)) >> 1]

void scsp_init(void) {
	scsp_couper();
	memset(reg, 0, sizeof(reg));
	attente = 0;
}

void scsp_couper(void) {
	for (int c = 0; c < SON_CANAUX; c++) {
		if (c < canaux)
			canal_arreter(c);
		proprio[c] = -1;
	}
	for (int s = 0; s < 32; s++) {
		slots[s].etat = EG_RELACHE;
		slots[s].niveau = 0;
		slots[s].canal = -1;
		slots[s].e = 0;
	}
}

// Minuteries : compte de 256 - valeur de départ, une marche tous les 2^préchelle échantillons (44,1 kHz) [doc SCSP].
static void minuterie_ecrite(int n, uint32_t v) {
	uint32_t pre = (v >> 8) & 7, depart = v & 0xFF;
	minuterie_programmer(n, (256 - depart) << pre);
}

// Appelé à l'expiration (son7.c) : bit en attente, puis le compteur repart de 0 jusqu'au débordement suivant (s'il n'est pas réécrit).
void scsp_minuterie_echue(int n) {
	attente |= n ? 0x80 : 0x40;
	uint32_t v = reg[(n ? 0x41A : 0x418) >> 1];
	minuterie_programmer(n, 256u << ((v >> 8) & 7));
}

uint32_t scsp_minuteries(void) { return attente; }

static int taux(int base, int r) {
	if (!r)
		return 0;
	int t = base + (r << 1);
	return t > 63 ? 63 : t < 0 ? 0 : t;
}

static uint32_t minuterie_canal(int s) {
	uint32_t p = R(s, 0x10);
	int oct = ((p >> 11) & 0xF) ^ 8;
	oct -= 8;
	uint32_t fns = p & 0x3FF;
	int div = slots[s].e ? slots[s].e->diviseur : 0;
	// fréquence = 44100 x 2^oct x (1024 + fns) / 1024 / 2^div ; minuterie DS = 16756991 / fréquence, arrondie (tronquée, et
	// avant le décalage d'octave, chaque note sortait trop aiguë : +3 cents en moyenne, jusqu'à +9, +18 à l'octave +1)
	uint64_t num = (uint64_t)16756991u * 1024u << div << (oct < 0 ? -oct : 0);
	uint64_t den = (uint64_t)(44100u * (1024u + fns)) << (oct > 0 ? oct : 0);
	uint64_t t = (num + den / 2) / den;
	return t < 1 ? 1 : t > 0xFFFF ? 0xFFFF : (uint32_t)t;
}

// Volume DS d'un slot : atténuation totale (enveloppe, TL, DISDL, MVOL) moins le gain du panoramique.
static void volume_ds(int s, int *vol, int *div, int *pan) {
	uint32_t niv = (uint32_t)slots[s].niveau >> 16;
	uint32_t r16 = R(s, 0x16), disdl = (r16 >> 13) & 7, dipan = (r16 >> 8) & 0x1F;
	*pan = TAB_PAN[dipan];
	if (!disdl || !niv) {
		*vol = 0;
		*div = 0;
		return;
	}
	int att = (0x3FF - (int)niv) + (R(s, 0x0C) & 0xFF) * 4 + (7 - (int)disdl) * 64 + (15 - (reg[0x400 >> 1] & 0xF)) * 32
	          - TAB_PAN_GAIN[dipan];
	if (att < 0)
		att = 0;
	int m = att >> 6, f = TAB_VOL[att & 63];
	if (m <= 2) {
		*vol = f;
		*div = m;
	} else if (m == 3) {
		*vol = f >> 1;
		*div = 2;
	} else {
		*vol = f >> (m - 4);
		*div = 3;
	}
}

static const son_echantillon *chercher(uint32_t cle, uint16_t lsa, uint16_t lea) {
	const son_echantillon *e = son->ech;
	for (uint32_t i = 0, n = son->nb_ech; i < n; i++)
		if (e[i].sa == cle && e[i].lsa == lsa && e[i].lea == lea)
			return &e[i];
	return 0;
}

void scsp_reserver_cd(bool oui) {
	if (oui && proprio[SON_CANAL_CD] >= 0) {   // note en cours sur ce canal : coupée (l'appelant reprend le canal)
		slots[proprio[SON_CANAL_CD]].canal = -1;
		proprio[SON_CANAL_CD] = -1;
	}
	canaux = oui ? SON_CANAL_CD : SON_CANAUX;
}

static void liberer(int s) {
	int c = slots[s].canal;
	if (c >= 0) {
		canal_arreter(c);
		proprio[c] = -1;
		slots[s].canal = -1;
	}
}

// Canal pour une nouvelle note : libre, sinon le plus faible des slots relâchés, sinon le plus faible de tous.
static int canal_pour(void) {
	int choix = -1;
	int32_t bas = 0x7FFFFFFF;
	for (int c = 0; c < canaux; c++) {
		if (proprio[c] < 0)
			return c;
		if (!canal_actif(c)) {   // échantillon sans boucle fini
			slots[proprio[c]].canal = -1;
			proprio[c] = -1;
			return c;
		}
	}
	for (int passe = 0; passe < 2 && choix < 0; passe++)
		for (int c = 0; c < canaux; c++) {
			slot_t *sl = &slots[proprio[c]];
			if ((passe || sl->etat == EG_RELACHE) && sl->niveau < bas) {
				bas = sl->niveau;
				choix = c;
			}
		}
	slots[proprio[choix]].canal = -1;
	canal_arreter(choix);
	proprio[choix] = -1;
	return choix;
}

static void depart(int s) {
	slot_t *sl = &slots[s];
	uint32_t r0 = R(s, 0), r8 = R(s, 8), ra = R(s, 0xA), p = R(s, 0x10);
	int oct = (((p >> 11) & 0xF) ^ 8) - 8, krs = (ra >> 10) & 0xF;
	int base = krs != 0xF ? oct + 2 * krs + (int)((p >> 9) & 1) : 0;
	sl->ar = TAB_AR[taux(base, r8 & 0x1F)];
	sl->d1r = TAB_DR[taux(base, (r8 >> 6) & 0x1F)];
	sl->d2r = TAB_DR[taux(base, (r8 >> 11) & 0x1F)];
	sl->rr = TAB_DR[taux(base, ra & 0x1F)];
	sl->dl = 0x1F - ((ra >> 5) & 0x1F);
	sl->tenue = (r8 >> 5) & 1;
	sl->niveau = 0x17F << 16;   // MAME : départ de l'attaque
	sl->etat = EG_ATTAQUE;
	liberer(s);
	uint32_t cle = (((r0 & 0xF) << 16) | R(s, 2)) | ((r0 >> 4) & 1) << 24 | ((r0 >> 5) & 3) << 25;
	sl->e = chercher(cle, R(s, 4), R(s, 6));
	if (!sl->e)
		return;   // échantillon absent de la banque convertie : note muette
	int c = canal_pour();
	int vol, div, pan;
	volume_ds(s, &vol, &div, &pan);
	sl->canal = c;
	proprio[c] = s;
	canal_jouer(c, (const void *)(uintptr_t)sl->e->adresse, sl->e->pnt, sl->e->len, sl->e->boucle, minuterie_canal(s), vol, div, pan);
}

static void touches(void) {   // KYONEX : chaque slot suit son KYONB [MAME : départ seulement depuis le relâchement]
	for (int s = 0; s < 32; s++) {
		bool kb = R(s, 0) & 0x800;
		if (kb && slots[s].etat == EG_RELACHE)
			depart(s);
		else if (!kb && slots[s].etat != EG_RELACHE)
			slots[s].etat = EG_RELACHE;
	}
}

static void maj_canal(int s) {
	int c = slots[s].canal;
	if (c < 0)
		return;
	int vol, div, pan;
	volume_ds(s, &vol, &div, &pan);
	canal_volume(c, vol, div, pan);
}

uint32_t scsp_lire(uint32_t a, int taille) {
	uint32_t o = a & 0xFFF;
	if (taille == 4)
		return scsp_lire(a, 2) << 16 | scsp_lire(a + 2, 2);
	uint32_t v = 0;
	if (o >= 0x420 && o < 0x422)
		v = attente;
	else if (o < sizeof(reg))
		v = reg[o >> 1];
	if (taille == 1)
		return o & 1 ? v & 0xFF : v >> 8;
	return v & 0xFFFF;
}

void scsp_ecrire(uint32_t a, uint32_t v, int taille) {
	uint32_t o = a & 0xFFF;
	if (taille == 4) {
		scsp_ecrire(a, v >> 16, 2);
		scsp_ecrire(a + 2, v & 0xFFFF, 2);
		return;
	}
	if (o >= sizeof(reg))
		return;   // DSP, pile d'échantillons : non rendus
	uint32_t w = reg[o >> 1];
	if (taille == 1)
		w = o & 1 ? (w & 0xFF00) | (v & 0xFF) : (w & 0x00FF) | (v & 0xFF) << 8;
	else
		w = v & 0xFFFF;
	o &= ~1u;
	if (o < 0x400) {
		int s = o >> 5, k = o & 0x1F;
		bool kx = k == 0 && (w & 0x1000);
		reg[o >> 1] = kx ? w & ~0x1000 : w;
		if (kx)
			touches();
		else if (k == 0x10 && slots[s].canal >= 0)
			canal_minuterie(slots[s].canal, minuterie_canal(s));
		else if (k == 0x0C || k == 0x16)
			maj_canal(s);
		return;
	}
	switch (o) {
	case 0x418:
		reg[o >> 1] = w;
		minuterie_ecrite(0, w);
		return;
	case 0x41A:
		reg[o >> 1] = w;
		minuterie_ecrite(1, w);
		return;
	case 0x420:
		return;   // SCIPD : seul le bit 5 (interruption manuelle) s'écrit ; sans objet
	case 0x422:   // SCIRE : acquittement
		attente &= ~w;
		return;
	case 0x400:   // MVOL
		reg[o >> 1] = w;
		for (int s = 0; s < 32; s++)
			maj_canal(s);
		return;
	default:
		reg[o >> 1] = w;
		return;
	}
}

void scsp_enveloppes(uint32_t n) {
	for (int s = 0; s < 32; s++) {
		slot_t *sl = &slots[s];
		int32_t avant = sl->niveau;
		switch (sl->etat) {
		case EG_ATTAQUE:
			if (sl->tenue) {
				sl->niveau = EG_MAX;
			} else {
				uint64_t x = (uint64_t)sl->niveau + (uint64_t)sl->ar * n;
				sl->niveau = x >= EG_MAX ? EG_MAX : (int32_t)x;
			}
			if (sl->niveau >= EG_MAX)
				sl->etat = EG_DECLIN1;
			break;
		case EG_DECLIN1: {
			int64_t x = (int64_t)sl->niveau - (int64_t)sl->d1r * n;
			sl->niveau = x < 0 ? 0 : (int32_t)x;
			if ((sl->niveau >> 21) <= sl->dl)
				sl->etat = EG_DECLIN2;
			break;
		}
		case EG_DECLIN2: {
			int64_t x = (int64_t)sl->niveau - (int64_t)sl->d2r * n;
			sl->niveau = x < 0 ? 0 : (int32_t)x;
			break;
		}
		default: {
			int64_t x = (int64_t)sl->niveau - (int64_t)sl->rr * n;
			sl->niveau = x < 0 ? 0 : (int32_t)x;
			break;
		}
		}
		if (sl->canal >= 0) {
			if (!canal_actif(sl->canal) || (sl->etat == EG_RELACHE && !sl->niveau))
				liberer(s);
			else if ((avant ^ sl->niveau) >> 16)
				maj_canal(s);
		}
	}
}
