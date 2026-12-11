// Journal de performance (perf.h). Allégé (audit, F5) : une seule salle en RAM, écrite dans fat:/perf.txt quand le
// jeu en sort (et par L+R+Select), lignes composées à la main : plus de tableau de 48 salles (18 Ko) ni de fprintf (vfprintf,
// 16 Ko).
#include <nds.h>
#include <stdio.h>
#include <string.h>
#include <malloc.h>

#include "perf.h"
#include "saturn_rt.h"
#include "salle_fichier.h"
#include "salle.h"

#if PERF

#define TICKS_MS 33514u      // ticks du compteur (timers 0 et 1, cpuStartTiming) par ms
#define TICKS_IMAGE 560190u  // ticks d'un retour vertical au suivant (33 513 982 Hz / 59,8261 Hz)

typedef struct {
	uint32_t n, max;
	uint64_t somme;
} Mesure;

typedef struct {
	uint16_t globale;
	uint32_t chargements, charge_max;   // images de logique où la DS a chargé la salle (exclues de « log »)
	uint32_t ch[CH_PARTIES], attente_max;   // parties de l'image de chargement la plus lente ; images sans rendu après
	uint32_t ch_lent[L_PARTIES];          // services de la DS dans cette image (disque, son, ouvrir : perf_lent)
	Mesure log, fen, v2j, ren, aff, n0, liste;
	uint32_t n0_nb;
	Mesure v2[V2_PARTIES];
	Mesure r[R_PARTIES], polys;           // parties du rendu, polygones (perf_rendu)
	Mesure transp;                        // faces semi-transparentes demandées (audit RAM)
	Mesure rang;                          // acteurs rangés dans une pile (rendu.c)
	Mesure gx, gx_fin;                    // attente du moteur géométrique (perf_r_gx, perf_r_gx_fin)
	Mesure poses;                         // poses du décor calculées (perf_r_poses)
	Mesure cel;                           // G2 : faces classées par la tâche des cellules (perf_r_cel)
	uint32_t cel_vues;                    // images du rendu faites avec les masques des cellules (perf_r_cel_vue)
	uint64_t blocs, blocs_vus, quads;
	Mesure tot_a, tot_b, vbl;             // image entière (perf_image)
	uint32_t tr_a[4], tr_b[4];            // images A et B par tranche : moins d'une demi-image, d'une image, de deux, plus
	uint32_t sautes;                      // images du jeu sans rendu (saut d'images, reglages/performances.xml)
	uint32_t vram_n, vram_tard, vram_fin, vram_pal, vram_cop;   // perf_vram
	uint32_t libre_entree, libre_min, libre_fin, rendues;
	uint32_t lent_max, lent[L_PARTIES], lent_n[L_PARTIES];   // image de logique la plus lente et ses services   // RAM libre en octets, pages prêtées rendues (audit RAM)
	uint32_t secours_entree;              // salles construites sur la DS (secours) avant l'entrée : les nouvelles sont une alerte
	int vides_entree;                     // appels vides déjà notés à l'entrée (perf_vide) : les suivants sont nouveaux ici
} Salle_perf;

uint32_t perf_fenetres, perf_n0, perf_n0_nb, perf_liste;
uint32_t perf_ch[CH_PARTIES];
uint32_t perf_lent[L_PARTIES], perf_lent_n[L_PARTIES];
uint32_t perf_r[R_PARTIES], perf_r_blocs, perf_r_blocs_vus, perf_r_quads;
uint32_t perf_r_transp, perf_r_rang;
uint32_t perf_r_gx, perf_r_gx_fin;
uint32_t perf_r_poses;
uint32_t perf_r_cel, perf_r_cel_vue;
unsigned perf_cache_pages;
uint32_t perf_textures_groupe;
uint32_t perf_pixels_max;
const char *perf_lancement;
uint32_t perf_v2[V2_PARTIES];
static Salle_perf salle;
static uint32_t vram_n, vram_tard, vram_fin, vram_pal, vram_cop;   // perf_vram, versés dans la salle par perf_affichage

// Ligne de fin d'écriture : 192..262 dans le retour vertical, 263+ si l'écriture déborde sur l'image suivante (0..191).
void perf_vram(uint32_t t0, bool palette) {
	uint32_t v = REG_VCOUNT, d = cpuGetTiming() - t0;
	if (v < 192)
		v += 263;
	vram_n++;
	if (v >= 215 && !salle_noir)   // écran caché (envoi pendant le noir, main.c) : rien n'est lu à l'écran
		vram_tard++;
	if (v > vram_fin)
		vram_fin = v;
	if (palette ? d > vram_pal : d > vram_cop)
		*(palette ? &vram_pal : &vram_cop) = d;
}
static bool salle_ok, ignorer, entete;
static uint32_t images;

static void noter(Mesure *m, uint32_t t) {
	m->n++;
	m->somme += t;
	if (t > m->max)
		m->max = t;
}

// --- lignes du journal, composées sans printf ---
static char ligne[320];
static int lp;
static void t_c(char c) { if (lp < (int)sizeof(ligne)) ligne[lp++] = c; }
static void t_s(const char *s) { while (*s) t_c(*s++); }
static void t_n(uint32_t v, int larg, char rempli) {   // décimal, cadré à droite sur larg caractères
	char t[10];
	int k = 0;
	do {
		t[k++] = (char)('0' + v % 10);
		v /= 10;
	} while (v);
	for (int i = k; i < larg; i++)
		t_c(rempli);
	while (k)
		t_c(t[--k]);
}
static void t_ms(uint64_t t) {   // ticks -> ms, un chiffre après la virgule
	uint32_t d = (uint32_t)(t * 10 / TICKS_MS);
	t_n(d / 10, 1, ' ');
	t_c('.');
	t_c((char)('0' + d % 10));
}
static void t_mm(const char *nom, const Mesure *m) {   // nom moyenne/max
	t_s(nom);
	t_ms(m->n ? m->somme / m->n : 0);
	t_c('/');
	t_ms(m->max);
}
// RAM libre comme main.c (memoire_libre) : blocs libérés du tas + reste jamais réservé, pas forcément d'un seul bloc.
static uint32_t libre(void) {
	return (uint32_t)_mallinfo_r(_REENT).fordblks + (uint32_t)(getHeapLimit() - getHeapEnd());
}
static void t_fin(FILE *f) {
	t_c('\n');
	fwrite(ligne, 1, lp, f);
	lp = 0;
}

// --- Mouchard des appels vides (saturn_service, branche par défaut) : adresse, nombre, salle où elle est vue la 1re fois ---
// Sert à trouver ce qui n'est pas traduit dans les endroits jamais testés : chaque partie est un test (docs/debug.md). Appels vides
// voulus, connus et documentés (docs/appels_systeme.md « Appels vides voulus ») : pas notés.
#define VIDES_MAX 48
static const uint32_t vides_voulus[] = {
	A(0x06013E28u),   // tâche du SH-2 esclave de 0x06018E1C : efface la liste VDP1 de l'esclave (liste du jeu non écrite sur DS)
	A(0x06018EF6u),   // tâche du SH-2 esclave de 0x06018E1C : 2e maillage des objets, fait par lv_esclave (liste_vdp1.c)
	0x0600CBCAu,   // retour dans la boucle du jeu (jmp de 0x0600E846, fin de combat) : la DS y reprend d'elle-même après l'appel
};
static uint32_t vides_adr[VIDES_MAX], vides_n[VIDES_MAX];
static uint16_t vides_salle[VIDES_MAX];
static int vides_nb;
static uint32_t vides_perdus;   // adresses de plus, liste pleine

void perf_vide(uint32_t a) {
	for (unsigned i = 0; i < sizeof(vides_voulus) / sizeof(vides_voulus[0]); i++)
		if (vides_voulus[i] == a)
			return;
	for (int i = 0; i < vides_nb; i++)
		if (vides_adr[i] == a) {
			vides_n[i]++;
			return;
		}
	if (vides_nb == VIDES_MAX) {
		vides_perdus++;
		return;
	}
	vides_adr[vides_nb] = a;
	vides_n[vides_nb] = 1;
	vides_salle[vides_nb] = rd16s(0x060FDD40u) & 0xFFFF;
	vides_nb++;
}

static void t_hex(uint32_t v, int chiffres) {
	static const char hex[] = "0123456789ABCDEF";
	for (int k = 4 * (chiffres - 1); k >= 0; k -= 4)
		t_c(hex[v >> k & 15]);
}
static void t_salle(uint32_t g) {   // 013_01 (0047) : fichier de la carte et n° dans la carte (table 0x06020348), salle globale
	uint32_t o = A(0x06020348u) + 8 * g;
	t_n(rd8(o) + 8, 3, '0'); t_c('_'); t_n(rd8(o + 1), 2, '0');
	t_s(" ("); t_hex(g, 4); t_c(')');
}

// --- Profil par échantillons (PERF_PROFIL, systemes.h ; docs/debug.md « Profil ») : une tâche de calico (timer 3, comme ses
// attentes) note PROFIL_HZ fois par seconde l'adresse ARM9 interrompue (pc, posée par __arm_excpt_irq en haut de la pile IRQ) et
// le lr du mode système (appelant d'une petite fonction : rd32, memcpy...). Tampon plein : un échantillon sur deux gardé et pas
// doublé, l'échantillonnage reste régulier sur toute la durée. outils/diagnostic/profil_ds.py range les adresses par fonction (.map).
// 1 : dernière image de logique lente (chargement de salle, bascule dans un groupe, plus de PROFIL_LENT_MS), écrite par L+R+Select.
// 2 : toute la salle (logique, rendu, attente du retour vertical), écrite à sa sortie et par L+R+Select.
#if PERF_PROFIL
#include <calico/system/tick.h>
#define PROFIL_N 512
#define PROFIL_HZ 4000u
#define PROFIL_LENT_MS 40u
typedef struct { uint32_t pc, lr; } Echantillon;
extern char __sp_irq[];   // ds9.ld de calico : haut de la pile IRQ, où __arm_excpt_irq pose r0-r3, r12, pc interrompu
static Echantillon prof_a[PROFIL_N];
static Echantillon *volatile prof_cur = prof_a;
static volatile uint32_t prof_n, prof_pas = 1, prof_compte;
static volatile bool prof_pause;
static TickTask prof_tache;
#if PERF_PROFIL == 1
static Echantillon prof_b[PROFIL_N];
static Echantillon *prof_garde;
static uint32_t prof_garde_n, prof_garde_pas, prof_garde_ticks;
static uint16_t prof_garde_salle;
static bool prof_garde_charg;
#endif

__attribute__((target("arm"), noinline)) static uint32_t lr_systeme(void) {   // mode IRQ : lr du mode système (= utilisateur)
	uint32_t lr, cpsr;
	__asm__ volatile("mrs %1, cpsr\n\torr %0, %1, #0x1F\n\tmsr cpsr_c, %0\n\tmov %0, lr\n\tmsr cpsr_c, %1" : "=&r"(lr), "=&r"(cpsr));
	return lr;
}

static void profil_tache(TickTask *t) {
	(void)t;
	if (prof_pause || ++prof_compte < prof_pas)
		return;
	prof_compte = 0;
	Echantillon *b = prof_cur;
	uint32_t n = prof_n;
	if (n == PROFIL_N) {
		for (uint32_t i = 0; i < PROFIL_N / 2; i++)
			b[i] = b[2 * i];
		n = PROFIL_N / 2;
		prof_pas *= 2;
	}
	b[n].pc = *(const volatile uint32_t *)((uintptr_t)__sp_irq - 4);
	b[n].lr = lr_systeme();
	prof_n = n + 1;
}

static void profil_vider(void) {
	IrqState st = irqLock();
	prof_n = 0;
	prof_pas = 1;
	prof_compte = 0;
	irqUnlock(st);
}

void perf_profil_image(void) {   // début d'une image de logique (main.c)
	static bool demarre;
	if (!demarre) {
		demarre = true;
		tickTaskStart(&prof_tache, profil_tache, ticksFromHz(PROFIL_HZ), ticksFromHz(PROFIL_HZ));
	}
#if PERF_PROFIL == 1
	profil_vider();
#endif
}

#if PERF_PROFIL == 1
// Fin d'une image de logique (perf_logique) : lente ou chargement, ses échantillons sont gardés pour le prochain L+R+Select.
static void profil_fin_image(uint32_t ticks, bool charg) {
	if (!charg && ticks < PROFIL_LENT_MS * TICKS_MS)
		return;
	IrqState st = irqLock();
	prof_garde = prof_cur;
	prof_garde_n = prof_n;
	prof_garde_pas = prof_pas;
	prof_cur = prof_cur == prof_a ? prof_b : prof_a;
	prof_n = 0;
	prof_pas = 1;
	prof_compte = 0;
	irqUnlock(st);
	prof_garde_ticks = ticks;
	prof_garde_salle = rd16s(0x060FDD40u) & 0xFFFF;
	prof_garde_charg = charg;
}
#endif

static void profil_lignes(FILE *f, const Echantillon *e, uint32_t n, uint32_t pas) {
	t_s(" : "); t_n(n, 1, ' '); t_s(" echantillons, 1 toutes les "); t_n(pas * 1000000u / PROFIL_HZ, 1, ' ');
	t_s(" us (pc:lr, outils/diagnostic/profil_ds.py)");
	t_fin(f);
	for (uint32_t i = 0; i < n; i += 8) {
		t_s("   ");
		for (uint32_t k = i; k < i + 8 && k < n; k++) {
			t_c(' '); t_hex(e[k].pc, 8); t_c(':'); t_hex(e[k].lr, 8);
		}
		t_fin(f);
	}
}

// Mode 1 : image gardée (une fois). Mode 2 : salle en cours depuis son entrée ou le dernier journal, puis remise à zéro.
static void profil_ecrire(FILE *f, bool select, uint16_t globale) {
#if PERF_PROFIL == 1
	(void)globale;
	if (!select || !prof_garde_n)
		return;
	t_s(prof_garde_charg ? "  profil chargement " : "  profil image lente ");
	t_salle(prof_garde_salle); t_c(' '); t_ms(prof_garde_ticks); t_s(" ms");
	profil_lignes(f, prof_garde, prof_garde_n, prof_garde_pas);
	prof_garde_n = 0;
#else
	(void)select;
	prof_pause = true;   // écriture sur la carte : ni échantillon, ni temps compté
	if (prof_n) {
		t_s("  profil salle "); t_salle(globale);
		profil_lignes(f, prof_cur, prof_n, prof_pas);
	}
	profil_vider();
	prof_pause = false;
#endif
}
#else
#define profil_ecrire(f, select, globale) ((void)0)
void perf_profil_image(void) {}
#endif

// Résumé (docs/debug.md « perf.txt ») : une ligne par salle, puis les alertes et les lignes de détail qui disent quelque chose ;
// PERF_DETAIL (systemes.h) écrit en plus toutes les lignes, comme avant.
#define SEUIL_RENDU_MS 12u   // ligne « ren » : rendu moyen au-dessus (la 3D a moins de 16,7 ms)
#define SEUIL_AFF_MS 4u      // ligne « v2 » : afficheur au pire au-dessus
#define SEUIL_LENT_MS 50u    // ligne « lent » : image de logique la plus lente au-dessus (hors chargement)
#define SEUIL_RAM_KO 48u     // alerte : RAM libre au plus bas en dessous
#define SEUIL_TRANSP 800u    // alerte : faces semi-transparentes d'une image au-dessus (liste VDP1 : 1 022 commandes au plus)

static uint32_t moyenne(const Mesure *m) { return m->n ? (uint32_t)(m->somme / m->n) : 0; }

static void salle_detail(FILE *f);

static void salle_ecrire(FILE *f) {
	const Salle_perf *s = &salle;
	if (!s->tot_a.n && !s->tot_b.n && !s->chargements)
		return;
	t_salle(s->globale);
	t_s(" img "); t_n(s->log.n, 1, ' ');
	t_mm(" | log ", &s->log); t_mm(" | rendu ", &s->ren); t_mm(" | aff ", &s->aff);
	t_s(" | perdues A "); t_n(s->tr_a[3], 1, ' '); t_c('/'); t_n(s->tr_a[0] + s->tr_a[1] + s->tr_a[2] + s->tr_a[3], 1, ' ');
	t_s(" B "); t_n(s->tr_b[3], 1, ' '); t_c('/'); t_n(s->tr_b[0] + s->tr_b[1] + s->tr_b[2] + s->tr_b[3], 1, ' ');
	if (s->sautes) { t_s(" sautees "); t_n(s->sautes, 1, ' '); }
	if (s->chargements) { t_s(" | charg "); t_ms(s->charge_max); t_s(" ms attente "); t_n(s->attente_max, 1, ' '); }
	if (s->libre_entree) { t_s(" | ram "); t_n(s->libre_min >> 10, 1, ' '); t_s(" Ko"); }
	t_fin(f);
	// alertes : ce qui doit rester à 0 ou sous un seuil
	bool a = false;
	#define ALERTE(nom) do { t_s(a ? " | " : "  ! "); t_s(nom); a = true; } while (0)
	if (s->vram_tard) { ALERTE("apres_214 "); t_n(s->vram_tard, 1, ' '); }
	if (s->libre_entree && (s->libre_min >> 10) < SEUIL_RAM_KO) { ALERTE("ram "); t_n(s->libre_min >> 10, 1, ' '); t_s(" Ko"); }
	if (salle_fichiers_secours > s->secours_entree) {
		ALERTE("secours "); t_n(salle_fichiers_secours - s->secours_entree, 1, ' ');
		t_s(" (absent "); t_n(salle_secours_cause[0], 1, ' '); t_s(" empreinte "); t_n(salle_secours_cause[1], 1, ' ');
		t_s(" place "); t_n(salle_secours_cause[2], 1, ' '); t_c(')');
	}
	if (s->transp.max > SEUIL_TRANSP) { ALERTE("transp "); t_n(s->transp.max, 1, ' '); }
	if (saturn_pile_alerte()) { ALERTE("pile "); t_n(saturn_pile_max(), 1, ' '); }
	if (vides_nb > s->vides_entree) { ALERTE("vides "); t_n((uint32_t)(vides_nb - s->vides_entree), 1, ' '); }
#if OPTI_RAM_MOTS
	if (saturn_autotest_erreurs) { ALERTE("ram_mots "); t_n(saturn_autotest_erreurs, 1, ' '); }
#endif
	#undef ALERTE
	if (a)
		t_fin(f);
	if (vides_nb > s->vides_entree) {   // appels vides vus pour la 1re fois dans cette salle : adresse et nombre d'appels
		for (int i = s->vides_entree; i < vides_nb; i++) {   // 12 par ligne (ligne de 320 caractères)
			if ((i - s->vides_entree) % 12 == 0)
				t_s("  vides");
			t_c(' '); t_hex(vides_adr[i], 8); t_s(" x"); t_n(vides_n[i], 1, ' ');
			if ((i - s->vides_entree) % 12 == 11 || i == vides_nb - 1)
				t_fin(f);
		}
	}
	if (PERF_DETAIL || moyenne(&s->ren) > SEUIL_RENDU_MS * TICKS_MS || moyenne(&s->log) > SEUIL_RENDU_MS * TICKS_MS
	    || s->aff.max > SEUIL_AFF_MS * TICKS_MS || s->lent_max > SEUIL_LENT_MS * TICKS_MS || s->chargements)
		salle_detail(f);
}

// Lignes de détail d'une salle (toutes avec PERF_DETAIL, sinon celles qui passent leur seuil).
static void salle_detail(FILE *f) {
	const Salle_perf *s = &salle;
	const bool tout = PERF_DETAIL;
	t_mm("  log ", &s->log); t_mm(" fen ", &s->fen); t_mm(" v2j ", &s->v2j); t_mm(" liste ", &s->liste);
	t_mm(" | image A ", &s->tot_a); t_mm(" B ", &s->tot_b); t_mm(" | apres_rv ", &s->vbl);
	t_s(" | tranches (<8,4 <16,7 <33,4 plus) A");
	for (int k = 0; k < 4; k++) { t_c(' '); t_n(s->tr_a[k], 1, ' '); }
	t_s(" B");
	for (int k = 0; k < 4; k++) { t_c(' '); t_n(s->tr_b[k], 1, ' '); }
	t_fin(f);
	if (s->ren.n && (tout || moyenne(&s->ren) > SEUIL_RENDU_MS * TICKS_MS)) {
		static const char *const r[R_PARTIES] = {" decor ", " acteurs ", " fx ", " fin "};
		t_s("  ren");
		for (int k = 0; k < R_PARTIES; k++)
			t_mm(r[k], &s->r[k]);
		t_mm(" | gx ", &s->gx); t_mm(" gx_fin ", &s->gx_fin);
		t_s(" | blocs "); t_n((uint32_t)(s->blocs_vus / s->ren.n), 1, ' '); t_c('/'); t_n((uint32_t)(s->blocs / s->ren.n), 1, ' ');
		t_s(" | quads "); t_n((uint32_t)(s->quads / s->ren.n), 1, ' ');
		t_s(" | polys "); t_n((uint32_t)(s->polys.somme / s->ren.n), 1, ' '); t_c('/'); t_n(s->polys.max, 1, ' ');
		t_s(" | transp "); t_n((uint32_t)(s->transp.somme / s->ren.n), 1, ' '); t_c('/'); t_n(s->transp.max, 1, ' ');
		t_s(" | rang "); t_n((uint32_t)(s->rang.somme / s->ren.n), 1, ' '); t_c('/'); t_n(s->rang.max, 1, ' ');
		t_s(" | poses "); t_n((uint32_t)(s->poses.somme / s->ren.n), 1, ' '); t_c('/'); t_n(s->poses.max, 1, ' ');
		t_s(" | cel "); t_n((uint32_t)(s->cel.somme / s->ren.n), 1, ' '); t_c('/'); t_n(s->cel.max, 1, ' ');
		t_s(" vues "); t_n((uint32_t)((uint64_t)s->cel_vues * 100 / s->ren.n), 1, ' '); t_c('%');
		t_s(" | textures "); t_n(perf_textures_groupe, 1, ' ');
		t_s(" | pixels "); t_n(perf_pixels_max, 1, ' '); t_s(" | pile "); t_n(saturn_pile_max(), 1, ' ');
		t_fin(f);
	}
	if (s->aff.n && (tout || s->aff.max > SEUIL_AFF_MS * TICKS_MS)) {
		static const char *const v2[V2_PARTIES] = {" bas ", " pal ", " charger ", " n1 ", " n0 ", " lignes ", " remise "};
		t_s("  v2");
		for (int k = 0; k < V2_PARTIES; k++)
			t_mm(v2[k], &s->v2[k]);
		t_mm(" | n0c ", &s->n0); t_s(" x"); t_n(s->n0_nb, 1, ' ');
		t_fin(f);
	}
	if (s->chargements) {
		static const char *const ch[CH_PARTIES] = {" jeu ", " liberer ", " salle ", " acteurs ", " rendu_salle ", " reste "};
		t_s("  charg "); t_n(s->chargements, 1, ' '); t_s(" max "); t_ms(s->charge_max); t_s(" :");
		for (int k = 0; k < CH_PARTIES; k++) { t_s(ch[k]); t_ms(s->ch[k]); }
		t_s(" | attente "); t_n(s->attente_max, 1, ' ');
		t_s(" | dont disque "); t_ms(s->ch_lent[L_DISQUE]); t_s(" son "); t_ms(s->ch_lent[L_SON_FICHIER] + s->ch_lent[L_SON_LIRE]);
		t_s(" ouvrir "); t_ms(s->ch_lent[L_OUVRIR]);
		// salles chargées depuis leur fichier / construites sur la DS (secours), depuis le démarrage (salle_fichier.h)
		t_s(" | fichiers "); t_n(salle_fichiers_lus, 1, ' '); t_s(" secours "); t_n(salle_fichiers_secours, 1, ' ');
		t_s(" (absent "); t_n(salle_secours_cause[0], 1, ' '); t_s(" empreinte "); t_n(salle_secours_cause[1], 1, ' ');
		t_s(" place "); t_n(salle_secours_cause[2], 1, ' '); t_s(", dernier "); t_n(salle_secours_derniere, 5, '0'); t_s(")");
		t_fin(f);
	}
	if (s->lent_max && (tout || s->lent_max > SEUIL_LENT_MS * TICKS_MS)) {   // image de logique la plus lente : services de la DS qui peuvent bloquer, temps (appels) ; reste = jeu
		static const char *const l[L_PARTIES] = {" disque ", " son_fichier ", " son_lire ", " ouvrir "};
		uint32_t somme = 0;
		t_s("  lent "); t_ms(s->lent_max); t_s(" :");
		for (int k = 0; k < L_PARTIES; k++) {
			t_s(l[k]); t_ms(s->lent[k]); t_s(" ("); t_n(s->lent_n[k], 1, ' '); t_s(")");
			somme += s->lent[k];
		}
		t_s(" reste "); t_ms(s->lent_max > somme ? s->lent_max - somme : 0);
		t_fin(f);
	}
	if (s->libre_entree && tout) {   // relevée à chaque image de logique, avant l'écriture du journal (audit RAM)
		t_s("  ram libre entree "); t_n(s->libre_entree >> 10, 1, ' '); t_s(" min "); t_n(s->libre_min >> 10, 1, ' ');
		t_s(" sortie "); t_n(s->libre_fin >> 10, 1, ' '); t_s(" Ko | pages rendues "); t_n(s->rendues, 1, ' ');
		t_fin(f);
	}
	if (s->vram_n && (tout || s->vram_tard)) {   // perf_vram : apres_214 doit rester à 0 (docs/affichage_ds.md §2)
		t_s("  vram ecritures "); t_n(s->vram_n, 1, ' '); t_s(" apres_214 "); t_n(s->vram_tard, 1, ' ');
		t_s(" ligne_fin_max "); t_n(s->vram_fin, 1, ' ');
		t_s(" | palette_max_us "); t_n(s->vram_pal * 1000 / TICKS_MS, 1, ' ');
		t_s(" copie_max_us "); t_n(s->vram_cop * 1000 / TICKS_MS, 1, ' ');
		t_fin(f);
	}
}

// Ajoute la salle en cours à fat:/perf.txt (sortie de salle, ou L+R+Select : la salle continue d'être mesurée).
static bool lent_auto;   // journal écrit seul après une image de logique de plus d'1 s (perf_logique)

static void journal(bool select) {
	FILE *f = fopen("fat:/perf.txt", "a");
	if (!f)
		return;
	if (!entete) {
		entete = true;
		t_s("=== demarrage : une ligne par salle (ms moyenne/max), ! alertes, details au-dessus des seuils (docs/debug.md) ===");
		t_fin(f);
		t_s("cache libfat "); t_n(perf_cache_pages, 1, ' '); t_s(" pages, lancement "); t_s(perf_lancement ? perf_lancement : "-");
		t_fin(f);
	}
	if (select) {
		t_s(lent_auto ? "--- image de plus d'1 s, ecrit seul, image de logique " : "--- L+R+Select, image de logique ");
		t_n(images, 1, ' '); t_s(" ---");
		t_fin(f);
	}
	salle_ecrire(f);
	profil_ecrire(f, select, salle.globale);
	if (select) {   // compteurs depuis le démarrage (une fois par L+R+Select, plus à chaque salle)
		t_s("  partie : salles fichiers "); t_n(salle_fichiers_lus, 1, ' '); t_s(" secours "); t_n(salle_fichiers_secours, 1, ' ');
		t_s(" (dernier "); t_n(salle_secours_derniere, 5, '0'); t_s(") | pixels max "); t_n(perf_pixels_max, 1, ' ');
		t_s(" | pile max "); t_n(saturn_pile_max(), 1, ' '); t_s(" | textures du groupe "); t_n(perf_textures_groupe, 1, ' ');
		t_s(" | appels vides "); t_n((uint32_t)vides_nb, 1, ' ');
		if (vides_perdus) { t_s(" (+"); t_n(vides_perdus, 1, ' '); t_s(" non notes)"); }
#if OPTI_RAM_MOTS
		t_s(" | ram mots : autotest "); t_n(saturn_autotest_n, 1, ' '); t_s(" erreurs "); t_n(saturn_autotest_erreurs, 1, ' ');
		t_s(" non alignes "); t_n(saturn_non_alignes, 1, ' ');
#endif
		t_fin(f);
		if (vides_nb) {
			t_s("  vides (adresse xappels, salle de la 1re fois)");
			t_fin(f);
			for (int i = 0; i < vides_nb; i++) {
				t_s("    "); t_hex(vides_adr[i], 8); t_s(" x"); t_n(vides_n[i], 1, ' '); t_c(' '); t_salle(vides_salle[i]);
				t_fin(f);
			}
		}
	}
	fclose(f);
}

// Salle courante du jeu (0x060FDD40). Changement de salle : la précédente est écrite, et les mesures sont ignorées jusqu'à la
// prochaine image de logique (l'écriture sur la carte tombe dans cette image).
static Salle_perf *courante(void) {
	uint16_t g = rd16s(0x060FDD40u) & 0xFFFF;
	if (salle_ok && salle.globale != g) {
		journal(false);
		salle_ok = false;
		ignorer = true;
	}
	if (!salle_ok) {
		memset(&salle, 0, sizeof(salle));
		salle.globale = g;
		salle.secours_entree = salle_fichiers_secours;
		salle.vides_entree = vides_nb;
		salle_ok = true;
	}
	return ignorer ? NULL : &salle;
}

void perf_logique(uint32_t log, uint32_t v2jeu, bool chargement) {
	images++;
#if PERF_PROFIL == 1
	profil_fin_image(log, chargement);   // avant l'écriture seule d'une image de plus d'1 s : son profil va dans ce perf.txt
#endif
	ignorer = false;
	Salle_perf *s = courante();
	// Image où le jeu change de salle et où la DS la charge aussitôt (bascule dans un groupe de salles, porte sans fondu) : la salle
	// vient de changer, l'image est ignorée pour la salle quittée mais comptée comme chargement de la nouvelle (avant : invisible).
	if (!s && chargement && salle_ok)
		s = &salle;
	if (s) {
		if (chargement) {
			s->chargements++;
			if (log > s->charge_max) {
				s->charge_max = log;
				memcpy(s->ch, perf_ch, sizeof(perf_ch));
				memcpy(s->ch_lent, perf_lent, sizeof(perf_lent));
			}
		} else {
			uint32_t l = libre();
			if (!s->libre_entree)
				s->libre_entree = s->libre_min = l;
			if (l < s->libre_min)
				s->libre_min = l;
			s->libre_fin = l;
			s->rendues = saturn_pages_rendues();
			noter(&s->log, log);
			if (log > s->lent_max) {
				s->lent_max = log;
				memcpy(s->lent, perf_lent, sizeof(perf_lent));
				memcpy(s->lent_n, perf_lent_n, sizeof(perf_lent_n));
			}
			if (log >= TICKS_MS * 1000u) {   // image figée plus d'1 s : salle écrite tout de suite, sans L+R+Select au bon moment
				lent_auto = true;
				journal(true);
				lent_auto = false;
			}
			noter(&s->fen, perf_fenetres);
			noter(&s->liste, perf_liste);
			noter(&s->v2j, v2jeu);
		}
	}
	perf_fenetres = 0;
	perf_liste = 0;
	memset(perf_ch, 0, sizeof(perf_ch));
	memset(perf_lent, 0, sizeof(perf_lent));
	memset(perf_lent_n, 0, sizeof(perf_lent_n));
}

void perf_attente(uint32_t images) {
	Salle_perf *s = courante();
	if (s && images > s->attente_max)
		s->attente_max = images;
}

void perf_image(bool logique, uint32_t total, uint32_t vbl, bool chargement) {
	Salle_perf *s = courante();
	if (!s || chargement)
		return;
	noter(logique ? &s->tot_a : &s->tot_b, total);
	(logique ? s->tr_a : s->tr_b)[total < TICKS_IMAGE / 2 ? 0 : total < TICKS_IMAGE ? 1 : total < 2 * TICKS_IMAGE ? 2 : 3]++;
	noter(&s->vbl, vbl);
}

void perf_saut(void) {
	Salle_perf *s = courante();
	if (s)
		s->sautes++;
}

void perf_rendu(uint32_t ren, uint32_t polys) {
	Salle_perf *s = courante();
	if (s) {
		noter(&s->ren, ren);
		for (int k = 0; k < R_PARTIES; k++)
			noter(&s->r[k], perf_r[k]);
		noter(&s->polys, polys);
		noter(&s->transp, perf_r_transp);
		noter(&s->rang, perf_r_rang);
		noter(&s->gx, perf_r_gx);
		noter(&s->gx_fin, perf_r_gx_fin);
		noter(&s->poses, perf_r_poses);
		noter(&s->cel, perf_r_cel);
		s->cel_vues += perf_r_cel_vue;
		s->blocs += perf_r_blocs;
		s->blocs_vus += perf_r_blocs_vus;
		s->quads += perf_r_quads;
	}
	memset(perf_r, 0, sizeof(perf_r));
	perf_r_blocs = perf_r_blocs_vus = perf_r_quads = perf_r_transp = perf_r_rang = perf_r_gx = perf_r_gx_fin = perf_r_poses = perf_r_cel = perf_r_cel_vue = 0;
}

void perf_affichage(uint32_t aff) {
	Salle_perf *s = courante();
	if (s) {
		s->vram_n += vram_n;
		s->vram_tard += vram_tard;
		if (vram_fin > s->vram_fin) s->vram_fin = vram_fin;
		if (vram_pal > s->vram_pal) s->vram_pal = vram_pal;
		if (vram_cop > s->vram_cop) s->vram_cop = vram_cop;
		noter(&s->aff, aff);
		if (perf_n0_nb) {
			noter(&s->n0, perf_n0);
			s->n0_nb += perf_n0_nb;
		}
		for (int i = 0; i < V2_PARTIES; i++)
			noter(&s->v2[i], perf_v2[i]);
	}
	perf_n0 = perf_n0_nb = 0;
	vram_n = vram_tard = vram_fin = vram_pal = vram_cop = 0;
	memset(perf_v2, 0, sizeof(perf_v2));
}

void perf_ecrire(void) {
	journal(true);
}

#endif
