// Programme ARM7 de Dark Savior DS : services de calico (alimentation, touches X/Y, écran tactile, horloge, carte SD) et pilote son
// 68000 de la Saturn traduit (pilote_son.c) qui joue sur les 16 canaux de la DS par scsp_ds.c. Remplace l'ARM7 par défaut de calico
// (ds7_maine.elf : son de libnds, micro, Wi-Fi, maxmod, inutilisés par le jeu). docs/son.md
//
// Le 68000 de la Saturn tourne en boucle (0x0A86-0x0B62) : boîte aux lettres, puis minuteries A / B du SCSP. Ici un tour de cette
// boucle (p68_tour) est fait à chaque réveil du fil du son : bloc de commande écrit par l'ARM9 (PXI), minuterie du SCSP échue, ou tic
// de 1 ms (enveloppes des notes).
#include <calico.h>
#include <nds.h>
#include <string.h>
#include "son7.h"

// RAM son en RAM principale réservée à l'ARM7 (0x02FCC000, section .sbss : hors du tas de l'ARM9) ; l'ARM9 la lit par son adresse,
// envoyée sur demande (son.c).
static son_partage son_ram __attribute__((section(".sbss.son_ram"), aligned(32)));

enum { MSG_REVEIL = 0x100 };   // événement d'une interruption (minuterie, tic) : bits de `evenements`
enum { EV_MINUTERIE_A = 1, EV_MINUTERIE_B = 2, EV_TIC = 4 };

static Mailbox boite;
static u32 boite_cases[32];
static TickTask minuteries[2], tic;
static bool marche;
static u64 tic_dernier;

static u8 pile_son[4096] __attribute__((aligned(8)));
static Thread fil_son;

// --- matériel (son7.h) ---
void canal_jouer(int c, const void *sad, uint16_t pnt, uint32_t len, bool boucle, uint32_t minuterie, int vol, int div, int pan) {
	REG_SOUNDxCNT(c) = 0;
	soundChPreparePcm(c, vol, (SoundVolDiv)div, pan, minuterie, boucle ? SoundMode_Repeat : SoundMode_OneShot, SoundFmt_ImaAdpcm, sad,
	                  pnt, len);
	soundChStart(c);
}

void canal_volume(int c, int vol, int div, int pan) {
	soundChSetVolume(c, vol, (SoundVolDiv)div);
	soundChSetPan(c, pan);
}

void canal_minuterie(int c, uint32_t minuterie) { soundChSetTimer(c, minuterie); }
void canal_arreter(int c) { REG_SOUNDxCNT(c) = 0; }
bool canal_actif(int c) { return soundChIsActive(c); }

void scsp_minuterie_echue(int n);   // scsp_ds.c

// Les interruptions ne mettent qu'un bit dans `evenements` et n'envoient un message de réveil que si aucun n'est déjà en attente.
// Un message par tic remplissait la boîte (32 cases) pendant la mise en route du pilote, lente sur vraie DS : le débordement de la
// minuterie A était alors perdu, elle ne repartait plus (0x184 figé à 0, mise en route ratée, 04/11).
static volatile u32 evenements;

static void signaler(u32 ev) {   // en interruption
	u32 avant = evenements;
	evenements = avant | ev;
	if (!avant)
		mailboxTrySend(&boite, MSG_REVEIL);
}

static void minuterie_fin(TickTask *t) { signaler(t == &minuteries[0] ? EV_MINUTERIE_A : EV_MINUTERIE_B); }

static void tic_fin(TickTask *t) {
	(void)t;
	signaler(EV_TIC);
}

static u32 prendre_evenements(void) {
	ArmIrqState st = armIrqLockByPsr();
	u32 e = evenements;
	evenements = 0;
	armIrqUnlockByPsr(st);
	return e;
}

// Minuteries A / B du SCSP (tempo de la musique, morceaux courts et effets). Sur Saturn le 68000 voit le débordement presque
// tout de suite et réécrit la valeur de départ : la période suivante part du débordement. Ici le fil du son le voit avec un
// retard (interruption, réveil, tour du pilote en cours) : compté depuis « maintenant », ce retard s'ajoutait à chaque période
// et la musique ralentissait (constaté par Aru le 04/11). Une valeur écrite pendant le tour qui traite le débordement compte donc
// depuis l'instant théorique du débordement.
static u64 prochaine[2], echeance[2];   // débordement programmé ; dernier débordement (instants théoriques, ticks)
static bool deborde[2];                 // débordement en cours de traitement (jusqu'à la fin du tour du pilote)

void minuterie_programmer(int n, uint32_t compte_44k) {
	tickTaskStop(&minuteries[n]);
	u64 maint = tickGetCount();
	u64 fin = (deborde[n] ? echeance[n] : maint) + ((u64)compte_44k * TICK_FREQ) / 44100u;
	prochaine[n] = fin;
	tickTaskStart(&minuteries[n], minuterie_fin, fin > maint ? (u32)(fin - maint) : 1, 0);
}

static void arreter(void) {
	marche = false;
	tickTaskStop(&minuteries[0]);
	tickTaskStop(&minuteries[1]);
	prendre_evenements();   // débordements d'avant l'arrêt
	scsp_couper();
	son_ram.etat = SON_ETAT_ARRETE;
}

static void minuterie_vue(int n) {   // débordement de la minuterie n (A = 0, B = 1)
	if (!marche)
		return;
	echeance[n] = prochaine[n];
	deborde[n] = true;
	scsp_minuterie_echue(n);
}

static void message(u32 m) {
	if (m == MSG_REVEIL)
		return;   // événements lus par boucle_son
	switch (m) {   // la boîte aux lettres reçoit la valeur envoyée par l'ARM9 telle quelle (exemple pxi de devkitPro)
	case SON_MSG_ADRESSE:
		pxiReply(PxiChannel_User0, (u32)&son_ram - MM_MAINRAM);
		return;
	case SON_MSG_ARRET:
		arreter();
		pxiReply(PxiChannel_User0, 0);
		return;
	case SON_MSG_RESET: {   // SNDON : le 68000 repart du vecteur de reset (mise en route 0x066A, 0x5490 en 0x180)
		// PROGRAM.006 (0x290A28) remet 0x180 à 0 juste après SNDON puis attend 0x5490 : sur Saturn le 68000 met plus longtemps à
		// démarrer. Ici le pilote attend cette remise à 0 (au plus 100 ms) avant sa mise en route, sinon le 0 effacerait le 0x5490.
		arreter();
		volatile u8 *pret = &son_ram.bas[0x180];
		pret[0] = pret[1] = 0xFF;
		pxiReply(PxiChannel_User0, 0);
		u64 t0 = tickGetCount();
		while ((pret[0] | pret[1]) && tickGetCount() - t0 < TICK_FREQ / 10)
			;
		scsp_init();
		memset(son_ram.pile, 0, sizeof(son_ram.pile));
		p68_demarrer();
		marche = true;
		son_ram.etat = SON_ETAT_MARCHE;
		return;
	}
	case SON_MSG_CD_JOUER:   // piste CD (son.c) : canal retiré au pilote, anneau joué en boucle
		scsp_reserver_cd(true);
		REG_SOUNDxCNT(SON_CANAL_CD) = 0;
		soundChPreparePcm(SON_CANAL_CD, 127, SoundVolDiv_1, 64, SON_CD_MINUTERIE, SoundMode_Repeat, SoundFmt_Pcm16, son_ram.cd, 0,
		                  SON_CD_ANNEAU / 2);
		soundChStart(SON_CANAL_CD);
		pxiReply(PxiChannel_User0, 0);
		return;
	case SON_MSG_CD_ARRET:
		REG_SOUNDxCNT(SON_CANAL_CD) = 0;
		scsp_reserver_cd(false);
		pxiReply(PxiChannel_User0, 0);
		return;
	case SON_MSG_ARRET_CANAUX:   // l'ARM9 va remplacer les échantillons
		son_ram.nb_ech = 0;
		scsp_couper();
		pxiReply(PxiChannel_User0, 0);
		return;
	default:   // SON_MSG_COMMANDE : bloc de commande écrit, traité par le tour qui suit
		return;
	}
}

static int boucle_son(void *arg) {
	(void)arg;
	tic_dernier = tickGetCount();
	tickTaskStart(&tic, tic_fin, ticksFromHz(1000), ticksFromHz(1000));
	for (;;) {
		u32 m = mailboxRecv(&boite);
		message(m);
		while (mailboxTryRecv(&boite, &m))
			message(m);
		u32 e = prendre_evenements();
		if (e & EV_MINUTERIE_A)
			minuterie_vue(0);
		if (e & EV_MINUTERIE_B)
			minuterie_vue(1);
		if (!marche)
			continue;
		u64 t = tickGetCount();
		u32 n = (u32)(((t - tic_dernier) * 44100u) / TICK_FREQ);
		if (n) {
			tic_dernier += ((u64)n * TICK_FREQ) / 44100u;
			scsp_enveloppes(n);
		}
		p68_tour();
		deborde[0] = deborde[1] = false;
	}
	return 0;
}

int main(void) {
	envReadNvramSettings();
	keypadStartExtServer();
	lcdSetIrqMask(DISPSTAT_IE_ALL, DISPSTAT_IE_VBLANK);
	irqEnable(IRQ_VBLANK);
	rtcInit();
	rtcSyncTime();
	pmInit();
	blkInit();
	touchInit();
	touchStartServer(80, MAIN_THREAD_PRIO);

	// Son : alimentation, ampli du haut-parleur, mélangeur à plein volume
	pmPowerOn(POWCNT_SOUND);
	pmSoundSetAmpPower(true);
	REG_SOUNDCNT = SOUNDCNT_ENABLE | SOUNDCNT_VOL(127);
	REG_SOUNDBIAS = 0x200;

	son = &son_ram;
	scsp_init();
	mailboxPrepare(&boite, boite_cases, sizeof(boite_cases) / sizeof(boite_cases[0]));
	pxiSetMailbox(PxiChannel_User0, &boite);
	threadPrepare(&fil_son, boucle_son, NULL, &pile_son[sizeof(pile_son)], MAIN_THREAD_PRIO - 0x10);
	threadAttachLocalStorage(&fil_son, NULL);
	threadStart(&fil_son);

	while (pmMainLoop())
		threadWaitForVBlank();
	return 0;
}
