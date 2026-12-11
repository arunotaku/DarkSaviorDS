// Son, côté ARM9 (docs/son.md) : RAM son de la Saturn (0x25A00000-0x25A7FFFF) vue par PROGRAM.006 traduit, partagée avec le
// pilote 68000 traduit qui tourne sur l'ARM7 (ds/arm7). Comme sur Saturn, le SH-2 écrit ses commandes dans la boîte aux lettres
// 0x100-0x13F, lit l'état du pilote (0x140, 0x180, 0x184...) et charge les fichiers du son en RAM son ; l'ARM7 joue les notes.
// Ordre des octets : celui de la Saturn (gros-boutiste), comme saturn_hi / saturn_lo.
// Cache de l'ARM9 (l'ARM7 n'en a pas et écrit dans la même mémoire) : chaque lecture relit la RAM principale (ligne invalidée
// avant) ; avant une écriture la ligne est invalidée aussi, pour que l'écriture aille droit en mémoire (pas d'allocation sur
// écriture) : une ligne sale écrite en entier effacerait ce que l'ARM7 a changé à côté (ex. 0x184 à côté de 0x180).
#include <nds.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "saturn_rt.h"
#include "son_partage.h"
#include "son.h"
#include "modules.h"
#include "perf.h"
#include "vdp2_rendu.h"   // vdp2_retours
#include "cd_pistes.h"   // CD_AVEC_SON (outils/son/exporter_cd.py)

static son_partage *son;   // dans la zone de RAM principale réservée à l'ARM7 (adresse demandée à l'ARM7)
static uint8_t *commune;   // échantillons de la partie commune (tas de l'ARM9) : chargés une fois au démarrage, comme 0BOOT.BIN
static uint32_t nb_communs;   // son->ech[0..nb_communs) : partie commune ; la banque suit
static int banque_chargee = -1;

// Lecture d'un fichier vers la RAM partagée avec l'ARM7 : par un tampon de l'ARM9, puis copie (la lecture NitroFS directe
// dans la zone de l'ARM7 bloquait au démarrage).
static uint32_t lire_vers(FILE *f, void *dst, uint32_t n) {
	static uint8_t t[2048] __attribute__((aligned(32)));
	uint32_t lu = 0;
	while (lu < n) {
		uint32_t k = n - lu < sizeof t ? n - lu : sizeof t;
		uint32_t r = fread(t, 1, k, f);
		memcpy((uint8_t *)dst + lu, t, r);
		lu += r;
		if (r < k)
			break;
	}
	return lu;
}

// Octet a de la RAM son (adresse Saturn masquée) ; NULL hors des zones gardées (son_partage.h).
static uint8_t *octet(uint32_t a) {
	a = (a & 0x0FFFFFFFu) - SON_RAM_SATURN;
	if (!son)
		return 0;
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

static void lignes(const void *p, uint32_t n, bool vider) {   // lignes de cache (32 octets) qui couvrent p..p+n-1
	uint32_t d = (uint32_t)p & ~31u, f = ((uint32_t)p + n + 31) & ~31u;
	if (vider)
		DC_FlushRange((const void *)d, f - d);
	else
		DC_InvalidateRange((const void *)d, f - d);
}

uint32_t son_lire(uint32_t a, int taille) {
	PERF_LENT_DEBUT;   // ligne « lent » de perf.txt (perf.h)
	uint32_t v = 0;
	for (int i = 0; i < taille; i++) {
		uint8_t *p = octet(a + i);
		if (p)
			lignes(p, 1, false);
		v = v << 8 | (p ? *(volatile uint8_t *)p : 0);
	}
	PERF_LENT_FIN(L_SON_LIRE);
	return v;
}

void son_ecrire(uint32_t a, uint32_t v, int taille) {
	uint32_t a0 = a & 0x0FFFFFFFu;
	if (a0 == SMPC_COMREG) {   // SMPC : 7 = SNDOFF (68000 arrêté), 6 = SNDON (68000 relancé depuis son reset) ; 0x290AA4
		if (son && (v & 0xFF) == 7)
			pxiSendAndReceive(PxiChannel_User0, SON_MSG_ARRET);
		else if (son && (v & 0xFF) == 6)
			pxiSendAndReceive(PxiChannel_User0, SON_MSG_RESET);
		return;
	}
	for (int i = 0; i < taille; i++) {
		uint8_t *p = octet(a + i);
		if (p) {
			lignes(p, 1, false);
			*p = (uint8_t)(v >> (8 * (taille - 1 - i)));
			lignes(p, 1, true);
		}
	}
	// mot de commande d'un des 4 blocs de la boîte aux lettres (0x100, 0x110, 0x120, 0x130) : réveille le pilote
	uint32_t o = a0 - SON_RAM_SATURN;
	if (son && o >= 0x100 && o < 0x140 && (o & 0xF) < 2)
		pxiSend(PxiChannel_User0, SON_MSG_COMMANDE);
}

// Ouvre nitro:/son/<nom>.bin et lit son en-tête ; NULL si absent ou invalide.
static FILE *ouvrir(const char *chemin, const char *magie, son_banque_entete *e) {
	PERF_LENT_DEBUT;
	FILE *f = fopen(chemin, "rb");
	PERF_LENT_FIN(L_OUVRIR);
	if (f && (fread(e, sizeof *e, 1, f) != 1 || memcmp(e->magie, magie, 4))) {
		fclose(f);
		f = 0;
	}
	return f;
}

// Partie commune nitro:/son/commune.bin : lue une fois au démarrage (sur Saturn, PROGRAM.494 en 0x8000 par 0BOOT.BIN, jamais
// réécrite). Table des échantillons dans son->ech[0..nb_communs), données dans `commune` (tas de l'ARM9, taille du fichier).
static bool charger_commune(void) {
	son_banque_entete e;
	FILE *f = ouvrir("nitro:/son/commune.bin", "DSC1", &e);
	if (!f)
		return false;
	commune = e.nb_ech <= SON_ECH_MAX ? malloc(e.taille_donnees) : 0;
	bool ok = commune && lire_vers(f, son->ech, e.nb_ech * sizeof(son_echantillon)) == e.nb_ech * sizeof(son_echantillon)
	          && fread(commune, 1, e.taille_donnees, f) == e.taille_donnees;
	fclose(f);
	if (!ok) {
		iprintf("\x1b[4;0HSon : commune.bin illisible ");
		return false;
	}
	for (uint32_t i = 0; i < e.nb_ech; i++)
		son->ech[i].adresse += (uint32_t)commune;
	DC_FlushRange(son->ech, e.nb_ech * sizeof(son_echantillon));
	DC_FlushRange(commune, e.taille_donnees);
	nb_communs = e.nb_ech;
	return true;
}

// Banque d'instruments convertie nitro:/son/banque_NNN.bin (outils/son/exporter_son.py), écrite sur place comme en 0x42640 sur
// Saturn : table des instruments, échantillons propres dans son->ech[nb_communs..) et son->banque. Les canaux de l'ARM7 sont coupés
// d'abord (ils lisent les échantillons).
static uint32_t charger_banque(int n) {
	son_banque_entete e;
	char chemin[32];
	chemin_numero(chemin, sizeof chemin, "nitro:/son/banque_", (uint32_t)n, ".bin");
	FILE *f = ouvrir(chemin, "DSB2", &e);
	if (!f)
		return 0;
	pxiSendAndReceive(PxiChannel_User0, SON_MSG_ARRET_CANAUX);   // son->nb_ech = 0, canaux coupés
	banque_chargee = -1;
	son_echantillon *ech = son->ech + nb_communs;
	bool ok = nb_communs + e.nb_ech <= SON_ECH_MAX && e.taille_donnees <= SON_BANQUE_TAILLE
	          && lire_vers(f, son->instr, SON_INSTR_TAILLE) == SON_INSTR_TAILLE
	          && lire_vers(f, ech, e.nb_ech * sizeof(son_echantillon)) == e.nb_ech * sizeof(son_echantillon)
	          && lire_vers(f, son->banque, e.taille_donnees) == e.taille_donnees;
	fclose(f);
	if (!ok) {
		iprintf("\x1b[4;0HSon : banque %d illisible ", n);
		return 0;
	}
	for (uint32_t i = 0; i < e.nb_ech; i++)
		ech[i].adresse += (uint32_t)son->banque;
	DC_FlushRange(son->instr, SON_INSTR_TAILLE);
	DC_FlushRange(ech, e.nb_ech * sizeof(son_echantillon));
	DC_FlushRange(son->banque, e.taille_donnees);
	lignes((const void *)&son->nb_ech, 4, false);   // ligne partagée avec etat (écrit par l'ARM7)
	son->nb_ech = nb_communs + e.nb_ech;   // en dernier : l'ARM7 ne cherche les échantillons qu'après
	lignes((const void *)&son->nb_ech, 4, true);
	banque_chargee = n;
	return 0x1800u + e.taille_donnees;
}

// Fichier PROGRAM.n lu par le GFS (0x06002EE8 / 0x06002FD4, saturn_rt.c) vers la RAM son (dest masquée) : séquences
// (0x70000, 0x74000), banques (0x42640, PROGRAM.484 et 486-490). Renvoie la taille lue (0 : non lu).
static uint32_t son_charger_(uint32_t n, uint32_t dest);
uint32_t son_charger(uint32_t n, uint32_t dest) {   // mesurée : ligne « lent » de perf.txt (perf.h)
#if PERF
	uint32_t ouvrir0 = perf_lent[L_OUVRIR];
#endif
	PERF_LENT_DEBUT;
	uint32_t lu = son_charger_(n, dest);
	PERF_LENT_FIN(L_SON_FICHIER);
#if PERF
	perf_lent[L_SON_FICHIER] -= perf_lent[L_OUVRIR] - ouvrir0;   // fopen compté à part (L_OUVRIR)
#endif
	return lu;
}

static uint32_t son_charger_(uint32_t n, uint32_t dest) {
	uint32_t o = (dest & 0x0FFFFFFFu) - SON_RAM_SATURN;
	if (!son)
		return 0;
	if (o == SON_INSTR_DEBUT && (n == 484 || (n >= 486 && n <= 490)))
		return charger_banque(n);
	if (o == 0x8000u && n == 494)   // partie commune (déjà en place, son_init) + banque 486 (première mise en place sur Saturn)
		return charger_banque(486);
	char chemin[48];
	chemin_numero(chemin, sizeof chemin, "nitro:/disque/PROGRAM.", n, "");
	PERF_LENT_DEBUT;
	FILE *f = fopen(chemin, "rb");
	PERF_LENT_FIN(L_OUVRIR);
	if (!f)
		return 0;
	uint8_t tampon[256];
	uint32_t lu = 0, k;
	while ((k = fread(tampon, 1, sizeof tampon, f)) > 0) {   // octet par octet dans les zones gardées (le reste est perdu)
		uint8_t *p0 = octet(dest + lu);
		if (p0)
			lignes(p0, k, false);
		for (uint32_t i = 0; i < k; i++) {
			uint8_t *p = octet(dest + lu + i);
			if (p)
				*p = tampon[i];
		}
		uint8_t *p = octet(dest + lu);
		if (p)
			lignes(p, k, true);
		lu += k;
	}
	fclose(f);
	return lu;
}

// Au démarrage (main.c) : adresse de la RAM son partagée, pilote PROGRAM.451 en 0x0, partie commune et banque 486 (contenu de la
// RAM son après le démarrage de la Saturn : PROGRAM.451 et PROGRAM.494, 0BOOT.BIN 0x06010A7E). Le pilote ne tourne pas encore : SNDON vient de PROGRAM.006
// (0x290BA0, son_demarrer).
bool son_init(void) {
	pxiWaitRemote(PxiChannel_User0);
	// zone de l'ARM7 : 0x02FCC000 (ds7.ld). En mode DS (4 Mo) c'est un miroir de 0x023CC000 : l'ARM9 passe par cette adresse-là,
	// dans sa région de RAM principale.
	uint32_t o = pxiSendAndReceive(PxiChannel_User0, SON_MSG_ADRESSE);
	if (!isDSiMode())
		o &= MM_MAINRAM_SZ_NTR - 1;
	son = (son_partage *)(MM_MAINRAM + o);
	DC_InvalidateRange(son, sizeof *son);
	FILE *f = fopen("nitro:/disque/PROGRAM.451", "rb");
	if (!f) {
		son = 0;
		return false;
	}
	size_t n = lire_vers(f, son->bas, SON_BAS_TAILLE);
	fclose(f);
	memset(son->bas + n, 0, SON_BAS_TAILLE - n);
	DC_FlushRange(son->bas, SON_BAS_TAILLE);
	// Comme 0BOOT.BIN : partie commune puis banque 486 (fin de PROGRAM.494)
	if (!charger_commune())
		return false;
	return charger_banque(486) != 0;
}

// --- Piste audio du CD (docs/son.md « CD ») ---
// Le jeu demande une piste par 0x0600321C (saturn_rt.c) : narrations de la légende (0-5), générique 505 (6-10), native 0 (11), lues
// sur le disque choisi par outils/son/exporter_cd.py (nitro:/cd/NN.cda, mu-law 8 bits mono 22 050 Hz). L'ARM7 joue l'anneau son->cd en boucle
// sur le canal SON_CANAL_CD ; l'ARM9 le remplit en avance, d'après le temps écoulé (retours verticaux : 280 095 tics du son
// chacun, 760 tics par échantillon), à chaque image (main.c) et à chaque question du jeu sur l'état du lecteur (0x0600319C).
#define CD_GARDE 1024u   // échantillons jamais réécrits devant la lecture estimée (le compteur avance par 368 échantillons)
static FILE *cd_f;
static uint32_t cd_total, cd_ecrit, cd_depart;   // échantillons de la piste ; écrits dans l'anneau ; retour vertical du départ
static bool cd_marche;
static int16_t cd_table[256];

static void cd_table_faire(void) {   // G.711 mu-law -> 16 bits (comme exporter_cd.py mulaw)
	for (int i = 0; i < 256; i++) {
		int u = ~i & 0xFF, t = (((u & 15) << 3) + 132) << ((u >> 4) & 7);
		cd_table[i] = (int16_t)(u & 0x80 ? 132 - t : t - 132);
	}
}

static uint32_t cd_lu(void) {   // échantillons joués depuis le départ (estimation)
	return (uint32_t)((uint64_t)(vdp2_retours - cd_depart) * 280095u / SON_CD_MINUTERIE);
}

// Écrit l'anneau jusqu'à l'échantillon `fin` (exclu) : données de la piste, puis silence.
static void cd_remplir(uint32_t fin) {
	static uint8_t t[512];
	while (cd_ecrit < fin) {
		uint32_t pos = cd_ecrit % SON_CD_ANNEAU, n = fin - cd_ecrit;
		if (n > SON_CD_ANNEAU - pos)
			n = SON_CD_ANNEAU - pos;
		if (n > sizeof t)
			n = sizeof t;
		uint32_t r = cd_ecrit < cd_total && cd_f ? fread(t, 1, n < cd_total - cd_ecrit ? n : cd_total - cd_ecrit, cd_f) : 0;
		int16_t *d = son->cd + pos;
		for (uint32_t i = 0; i < n; i++)
			d[i] = i < r ? cd_table[t[i]] : 0;
		DC_FlushRange((void *)((uint32_t)d & ~31u), (((uint32_t)(d + n) + 31) & ~31u) - ((uint32_t)d & ~31u));
		cd_ecrit += n;
	}
}

void son_cd_arreter(void) {
	if (cd_marche && son)
		pxiSendAndReceive(PxiChannel_User0, SON_MSG_CD_ARRET);
	cd_marche = false;
	if (cd_f)
		fclose(cd_f);
	cd_f = NULL;
}

// Fichier « CDA2 » joué sur le canal du CD (narrations, son de la vidéo : video.c). Faux : rien n'est joué.
bool son_flux_jouer(const char *chemin) {
	son_cd_arreter();
	if (!son)
		return false;
	cd_f = fopen(chemin, "rb");
	uint32_t e[2];
	if (!cd_f || fread(e, 4, 2, cd_f) != 2 || memcmp(e, "CDA2", 4)) {
		son_cd_arreter();
		return false;
	}
	if (!cd_table[0])
		cd_table_faire();
	cd_total = e[1];
	cd_ecrit = 0;
	cd_remplir(SON_CD_ANNEAU - CD_GARDE);
	pxiSendAndReceive(PxiChannel_User0, SON_MSG_CD_JOUER);
	cd_depart = vdp2_retours;
	cd_marche = true;
	return true;
}

uint32_t son_flux_lu(void) {
	return cd_marche ? cd_lu() : 0;
}

void son_cd_jouer(uint32_t piste) {
	son_cd_arreter();
	if (piste >= 32 || !(CD_AVEC_SON >> piste & 1))
		return;
	char chemin[32];
	snprintf(chemin, sizeof chemin, "nitro:/cd/%02u.cda", (unsigned)piste);
	son_flux_jouer(chemin);
}

void son_cd_avancer(void) {
	if (!cd_marche)
		return;
	uint32_t lu = cd_lu();
	if (lu >= cd_total + 368u) {   // fin de la piste jouée (un retour vertical de marge)
		son_cd_arreter();
		return;
	}
	cd_remplir(lu + SON_CD_ANNEAU - CD_GARDE);
}
