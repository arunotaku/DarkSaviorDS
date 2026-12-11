// Dark Savior DS.
// Écran du haut : la salle en 3D, avec la caméra du jeu. Écran du bas : informations (plus tard le carnet).
// Les salles sont construites depuis la carte en RAM Saturn après chaque entrée de salle du jeu (salle_ram.c, 0x0601786C).

#include <nds.h>
#include <filesystem.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <malloc.h>

#include "salle.h"
#include "salle_ram.h"
#include "modules.h"
#include "acteurs.h"
#include "rendu.h"
#include "sprites.h"
#include "palettes.h"
#include "saturn_rt.h"
#include "son.h"
#include "dialogue.h"
#include "carnet.h"
#include "sauvegarde.h"
#include "vdp2_rendu.h"
#include "perf.h"
#include "images.h"
#include "titre.h"
#include "triches.h"   // triches et codes Action Replay de cheats.xml (facultatifs)
#include "debug.h"   // écran du bas : compteur FPS, nom de la salle (reglages/debug.xml, facultatif)
#include "reglages_performances.h"   // saut d'images (reglages/performances.xml)
#if VIEWER
#include "viewer.h"   // ROM viewer (extra local, construire_viewer.bat) : main.c ne fait que passer la main à viewer_main
#endif

static Salle *salle;   // salle affichée, dans le groupe préparé (salle.c), NULL si aucune
static Acteurs acteurs;
static Camera camera;

#if ECRAN_FPS
// RAM encore libre (blocs libérés du tas + reste jamais réservé jusqu'à la limite du tas), en octets, pas forcément d'un seul bloc.
static long memoire_libre(void) {
	// _mallinfo_r et non mallinfo : mallinfo vit avec malloc_stats, qui tire fiprintf (docs/ram.md)
	return (long)_mallinfo_r(_REENT).fordblks + (long)(getHeapLimit() - getHeapEnd());
}
#endif

// Fondu au noir en cours (état 0x060FE176, nibble bas 1, lancé par 0x060124EA ; bit 7 = fini, 0x0600C96E). Au passage d'une porte
// (0x0600CEEE), la Saturn lance ce fondu puis charge la salle (0x0600DAFA) pendant qu'il tourne : le VDP1 garde l'ancienne image,
// qui s'assombrit, et 0x0601251A attend le noir avant d'ouvrir sur la nouvelle salle. La DS fait pareil : salle construite au noir,
// dernière image gardée jusque-là (docs/fx_palettes.md).
// --- Manette : aucun appui perdu (docs/performance.md « Saut d'images ») ---
// Lue à chaque retour vertical (vblank_irq -> manette_vblank, 60 fois par seconde) et non plus une fois par tour de boucle : un
// appui fait entre deux images du jeu, ou pendant une image longue, était perdu s'il était relâché avant l'image suivante. Chaque
// changement d'état part dans une file ; une image du jeu prend les changements dans l'ordre tant qu'aucune touche ne change deux
// fois : un appui relâché avant l'image est vu (appuyé) par une image, puis relâché par la suivante ; un 2e appui de la même touche
// va à l'image d'après. Limites : un appui plus court qu'un retour vertical (16,7 ms) n'est pas lu ; file pleine (16 changements
// en attente, chargement) : le dernier état remplace le précédent.
// Manette Saturn : haut 0x1000, bas 0x2000, gauche 0x4000, droite 0x8000, A (épée) 0x0400, C (courir) 0x0200, B (saut) 0x0100,
// X 0x0040 (carnet : 0x0600F484 -> 0x0600F42C), Start 0x0800 (passer l'intro du prologue ; pas avec L+R : triches).
// Caméra de la Saturn [vérifié : désassemblage 0x0600F4D4, 0x06010626, 0x060106E8] : R 0x0080 tenu = regarder autour (croix :
// angles 0x060FDD52 ±12 / 0x060FDD54 ±30), L 0x0008 tenu = Garian ne marche plus, la croix tourne la caméra (0x060FDD58 / 5A) ;
// dans ces deux modes Z 0x0010 rapproche (focale +10, 633 au plus) et Y 0x0020 éloigne (-10, 355 au moins). DS : L et R tenus
// donnent L et R ; X et Y y deviennent Z et Y (le carnet et la course ne servent pas dans ces modes : 0x0600F484 saute ailleurs).
// L n'est pas donné si superSaut ou modeClip est actif (L sert à la triche), R pas si la sauvegarde instantanée l'est (R relâché
// sauve). L et R ensemble vont au jeu comme sur Saturn : 0x0600F4D4 teste R avant L, le mode R reste et la caméra ne se recentre
// que sans L ni R (0x06010806, 0x06010836) ; Start n'est pas donné avec L+R (triches L+R+Start, L+R+Select). docs/camera.md
// A va toujours au jeu : la fenêtre de texte du jeu lit la manette elle-même (0x293B34 -> 0x2A6F62), et le jeu ne donne pas la
// main à Garian pendant un message (0x0601325E teste 0x2FB03D) [vérifié : désassemblage]. docs/dialogues.md
#define FILE_PAD 16
static volatile u32 file_pad[FILE_PAD];
static volatile u32 file_debut, file_fin;   // compteurs croissants : file vide si égaux
static u32 pad_lu;      // dernier état mis dans la file (interruption)
static u32 pad_donne;   // dernier état donné au jeu

static u32 pad_saturn(u32 k) {
	u32 pad = 0;
	if (k & KEY_UP)    pad |= 0x1000;
	if (k & KEY_DOWN)  pad |= 0x2000;
	if (k & KEY_LEFT)  pad |= 0x4000;
	if (k & KEY_RIGHT) pad |= 0x8000;
	if (k & KEY_A)     pad |= 0x0400;
	if (k & KEY_Y)     pad |= 0x0200;
	if (k & KEY_B)     pad |= 0x0100;
	if (k & KEY_X)     pad |= 0x0040;
	if ((k & KEY_START) && !((k & KEY_L) && (k & KEY_R)))
		pad |= 0x0800;
	bool l = (k & KEY_L) && !(CHEAT_SUPER_SAUT || CHEAT_MODE_CLIP), r = (k & KEY_R) && !CHEAT_SAUVEGARDE_INSTANTANEE;
	if (l || r) {   // L et R ensemble : les deux bits, le jeu choisit R (0x0600F4D4 teste R avant L) et ne recentre pas
		pad = (pad & ~0x0240u) | (l ? 0x0008 : 0) | (r ? 0x0080 : 0);
		if (k & KEY_X) pad |= 0x0010;
		if (k & KEY_Y) pad |= 0x0020;
	}
	return pad;
}

// Appelée par vblank_irq (vdp2_rendu.c). keypadGetState (calico) : lecture des touches, X et Y comprises, sans état modifié.
void manette_vblank(void) {
	u32 p = pad_saturn(keypadGetState());
	if (p == pad_lu)
		return;
	pad_lu = p;
	if (file_fin - file_debut < FILE_PAD)
		file_fin++;
	file_pad[(file_fin - 1) % FILE_PAD] = p;
}

// État de la manette pour une image du jeu (voir plus haut).
static u32 pad_prendre(void) {
	u32 p = pad_donne;
	int ie = enterCriticalSection();
	while (file_debut != file_fin) {
		u32 e = file_pad[file_debut % FILE_PAD];
		if ((e ^ p) & (p ^ pad_donne))   // une touche déjà changée pour cette image changerait encore : image suivante
			break;
		p = e;
		file_debut++;
	}
	leaveCriticalSection(ie);
	pad_donne = p;
	return p;
}

// --- Triches superSaut et modeClip (decompilation/outils/cheats.xml, docs/debug.md « Triches ») ---
bool triche_saut, triche_clip;   // posées avant chaque image du jeu (boucle principale)
bool triche_wagonnet;            // wagonnet : Y appuyé depuis l'image précédente du jeu (prise par wagonnet_fin)

// wagonnet (decompilation/outils/cheats.xml, docs/debug.md « Triches ») : appelée en tête de 0x0601CA48 (pas du wagonnet de la mine, GBR =
// wagonnet) quand Y vient d'être appuyé. Le chemin de rails de la salle (octets, pointeur *(GBR + 0xE0)) est avancé jusqu'à son
// 0xFF : 0x0601CA48 fait alors, à cette image, le passage à la salle suivante du jeu (0x0601CA6C : arrivée *(GBR + 0xE6), mode 4),
// comme au bout des rails. Rien si le chemin finit par 0xFE (dernière salle : le wagonnet s'arrête) ou pendant une chute (-3).
void wagonnet_fin(void) {
	uint32_t p = rd32(GBR + 0xE0u), b;
	if (p == 0xFFFFFFFDu)
		return;
	while ((b = rd8(p)) != 0xFF) {
		if (b == 0xFE)
			return;
		p++;
	}
	wr32(GBR + 0xE0u, p);
}

// modeClip : 0x06012168 (une case du bord avant de Garian, couches de la grille de collision, docs/donnees_jeu.md « Collisions »)
// sans le blocage par la hauteur. Entrée : r1 case, r4 pieds, r8 tête (unités du jeu), r13 marche permise (32 au sol, 0 en l'air,
// 0x06011F2C), r6 octet de sortie. Sortie comme le jeu : octet écrit en r6 (0xFF = case bloquée, sinon hauteur à monter), r6 et r1
// avancés. Bloquent encore : case sans sol (couche A = 0xFF : limite de la salle) et drapeau 0x80 du plan de l'étage (murs
// invisibles). Marche plus basse que r13 : montée comme le jeu ; plus haute (caisse, mur, porte) : traversée à la même hauteur.
// Étage : 1 si les pieds sont sous le sol A ou la tête sous le plafond B, 2 de même avec C / D, sinon 3 (choix de 0x06012168).
void mode_clip_case(void) {
	uint32_t i = R[1], pieds = R[4], tete = R[8];
	uint32_t a = rd8(0x002DB004u + i) * 8, b = rd8(0x002DF004u + i) * 8, c = rd8(0x002E3004u + i) * 8;
	uint32_t d = rd8(0x002E7004u + i) * 8, e = rd8(0x002EB004u + i) * 8;
	uint32_t sol, plan, v;
	if (pieds < a || b >= tete)
		sol = a, plan = 0x002EF004u;
	else if (pieds < c || d >= tete)
		sol = c, plan = 0x002F3004u;
	else
		sol = e, plan = 0x002F7004u;
	if (a == 0xFFu * 8 || (rd8(plan + i) & 0x80))
		v = 0xFFFFFFFFu;
	else
		v = pieds < sol && sol - pieds < R[13] ? sol - pieds : 0;
	R[7] = v;
	wr8(R[6], v);
	R[6]++;
	R[1]++;
}

// Fondu de fermeture en cours : état 0x060FE176, nibble bas 1 = vers le noir (0x060124EA), 4 = vers le blanc (0x06012502) ; 2 et 8 =
// ouvertures (0x060124F6, 0x0601250E) ; fin : nibble à 0, bit 7 (0x0600C96E) [vérifié : code traduit 0x0600C8D6]. Avant, seul 1 était
// testé : au fondu blanc (mode 6, 0x0600CDA6), la salle était construite et montrée pendant la fermeture.
// Luminosité des deux écrans au bout (REG_MASTER_BRIGHT : mode 1 blanc ou 2 noir, facteur 16) : écran caché (fondus du jeu par
// lum_irq de vdp2_rendu.c, noir tenu après le titre).
static bool ecran_cache(void) {
	u16 h = REG_MASTER_BRIGHT, b = REG_MASTER_BRIGHT_SUB;
	return (h >> 14) && (b >> 14) && (h & 0x1F) >= 16 && (b & 0x1F) >= 16;
}
#define ENVOI_NOIR_TICKS (12u * 33514u)   // 12 ms par image au plus (son et interruptions continuent)

static bool fondu_fermeture(void) {
	u32 e = rd8(0x060FE176u) & 0x0F;
	return e == 1 || e == 4;
}

// carte : n° de fichier - 8 de la carte en RAM (0x060FDC51) ; g : salle globale du jeu (0x060FDD40). Salle déjà préparée
// (voisine sans fondu de la précédente, porte ou script « mode 4 », liens_salles.h) : simple bascule ; sinon son groupe est construit.
// Renvoie 0 en cas d'échec, 1 si le groupe a été construit, 2 pour une bascule.
static int charger(int carte, int g) {
#if PERF
	u32 t = cpuGetTiming(), t_avant;
#define PERF_ETAPE(k) (t_avant = t, t = cpuGetTiming(), perf_ch[k] += t - t_avant)
#else
#define PERF_ETAPE(k) ((void)0)
#endif
	Salle *s = salle_preparee(g);
	int rep = 2;
	// cases des sprites rendues à chaque entrée de salle, comme la Saturn (0x06017F88 les redonne à l'entrée) : sinon, de salle en
	// salle du même groupe, les cases des objets quittés gardaient leur place dans la zone (sprites disparus à Jailer Island)
	sprites_ram_oublier();
	saturn_pages_alleger();   // pages prêtées seulement lues rendues au tas (saturn_rt.c)
	PERF_ETAPE(CH_LIBERER);   // place libre des cases refaite (salle_zone_cases_vider)
	if (!s) {
		salle = NULL;
		PERF_ETAPE(CH_LIBERER);
		bool ok = salle_construire(carte, g);
		PERF_ETAPE(CH_DSV);
		if (!ok)
			return 0;
		s = salle_preparee(g);
		rep = 1;
	}
	salle = s;
	PERF_ETAPE(CH_ACTEURS);
	rendu_salle(salle);
	PERF_ETAPE(CH_RENDU);
	camera.cible[0] = salle->centre[0];
	camera.cible[1] = 0;
	camera.cible[2] = salle->centre[2];
	PERF_ETAPE(CH_RESTE);
	return rep;
}

// Garian : l'état vient de la logique du jeu Saturn (outils/traduction/generer_saturn_c.py). x et z sont échangés par rapport aux quads.
#define OBJET_JOUEUR 0x060DEF00u
// Fichier de sprites de Garian (+0x60) : PROGRAM.108 (garian.dss) + 8, chargé après 115 (6728 o) en 0x06030000 par 0x06017D80
// (table 0x060184B6) : 0x06031A50 dans tous les dumps de jeu sauf GARIANIMPLORE. Là, la native de script 0x0027C6F6 (PROGRAM.003)
// a copié dans Garian l'apparence de l'objet 0x060DF500 (+0x10-0x30 dont la palette +0x24, fichier +0x60, image +0x64, +0x68) :
// +0x60 = 0x060D0008 (PROGRAM.190, Garian à genoux). La Saturn dessine Garian comme tout objet (0x06018E1C -> 0x0601936E, image
// lue en +0x64 du fichier +0x60) : garian.dss ne sert que pour PROGRAM.108, sinon Garian est lu en RAM comme les PNJ.
// +0x60 = 0 : objet pas encore créé (dumps des menus), garian.dss comme avant.
// Pas A(...) : 0x06031A50 est une donnée (même place sur les 3 disques : 115 et 108 identiques, table 0x060184B6 et 0x06017D80
// identiques), mais tombe dans le code du titre 506 chargé à la même adresse : A() la décalerait (EU 0x06031A80, JP 0x06031A40)
// et Garian passerait par la case RAM, rendue à chaque flash du sol : sprite absent au lieu de la silhouette (docs/sprites.md §5).
#define GARIAN_FICHIER (0x06030000u + 0x1A50u)

static void saturn_lire(Personnage *p) {
	p->z = (s16)rd16s(OBJET_JOUEUR + 0);
	p->y = (s16)rd16s(OBJET_JOUEUR + 2);
	p->x = (s16)rd16s(OBJET_JOUEUR + 4);
	p->image = rd8(OBJET_JOUEUR + 0x28);
	// droite et gauche : sprite retourné, comme tout objet dessiné par 0x0601936E : (0x060FDD6E + +0x69) & 1 (0x060FDD6E vaut 3 dans
	// les dumps du prologue et du logo, 2 ailleurs) ; avant, +0x69 seul : Garian retourné à tort quand 0x060FDD6E est impair
	p->miroir = ((rd8(0x060FDD6Eu) + rd8(OBJET_JOUEUR + 0x69)) & 1) != 0;
	u32 fichier = rd32(OBJET_JOUEUR + 0x60);
	// Monstre capturé joué en combat [vérifié : code traduit 0x0027AEDE, 0x0600EA0A, 0x0027CCDA] : son fichier est lu
	// en *0x060FD8C4 = 0x06031A48, à la place de PROGRAM.108, et +0x60 reste 0x06031A50 : l'adresse ne suffit pas. PROGRAM.108
	// commence par 0, 0 ; les 61 fichiers de combattants de 0x060184B0 par l'adresse de leur portrait (+0 et +4 non nuls)
	// [vérifié : extrait/disc_us]. 0x0600E9B8 relit PROGRAM.108 après le combat.
	p->objet_ram = fichier && (fichier != GARIAN_FICHIER || rd32(GARIAN_FICHIER - 8)) ? OBJET_JOUEUR : 0;
	// Pas le monstre capturé (+0x60 = GARIAN_FICHIER) : garian.dss n'est pas son image.
	p->repli_dss = p->objet_ram && fichier != GARIAN_FICHIER;
	// boucle d'affichage 0x06018E1C (part de 0x060DEF00) : objet sauté si +0xA bit 0x80 ou +9 bit 0x01 (0x06018E50),
	// puis si 0x06014388 le voit hors écran ou trop loin
	p->visible = !((rd8(OBJET_JOUEUR + 0xA) & 0x80) || (rd8(OBJET_JOUEUR + 9) & 0x01))
	             && acteurs_sprite_a_lecran(OBJET_JOUEUR);
}

#define CALL_JEU(a) (R[15] = saturn_pile_libre(), call_static(a))   // pile sous celle du jeu s'il attend une image (saturn_rt.c)

// Travail d'après chaque retour vertical (docs/performance.md §1). sprites faux : retour vertical du milieu d'une tranche
// (docs/performance.md §2) ; les cases des sprites ne sont copiées qu'à celui qui suit glFlush, car le panneau demandé au rendu prend la
// taille de l'image demandée (sprites_dessiner) : copiée plus tôt, elle irait sous l'ancienne scène encore affichée.
// Temps de jeu (TIME des slots de sauvegarde) : sur Saturn, l'interruption de fin de retour vertical 0x0600C97A
// (vecteur 0x41, table 0x0600C81C) l'avance à chaque retour vertical (60 Hz) : 0x060FE130 images (0..3599), puis 0x060FE12E
// minutes (0..59), puis 0x060FE12C heures ; rien si A+B+C+Start sont tenus (0x060FE764 & 0x0F00 : remise à zéro du jeu
// 0x0600CA02, faite sur DS par saturn_rt.c ceder) [vérifié : désassemblage PROGRAM.002 0x0600C9B8-0x0600C9F0]. Cette interruption n'est pas
// exécutée sur DS : TIME restait à 00:00. Lu par le résumé des slots 0x2A0CB4, sauvé avec le slot (table 0x2B80A4), remis à 0
// par 0x0600D2EA (titre). Appelée une fois par retour vertical passé (compteur vdp2_retours). docs/sauvegarde.md
static void temps_de_jeu(void) {
	if ((rd32(0x060FE764u) & 0x0F00u) == 0x0F00u)
		return;
	u32 v = (rd16s(0x060FE130u) + 1) & 0xFFFF;   // mov.w (signe étendu) puis cmp/hs : 0x8000-0xFFFF repartent aussi à 0
	wr16(0x060FE130u, v);
	if (v < 0x0E10u)
		return;
	wr16(0x060FE130u, 0);
	v = (rd16s(0x060FE12Eu) + 1) & 0xFFFF;
	wr16(0x060FE12Eu, v);
	if (v < 0x3Cu)
		return;
	wr16(0x060FE12Eu, 0);
	wr16(0x060FE12Cu, rd16s(0x060FE12Cu) + 1);
}

// Compte à rebours du jeu (minutes 0x060FE14C, demi-images 0x060FE14E : routine 0x0600D05C, une fois par image logique de la
// boucle 0x0600CB88). Le disque européen le compte en images de 50 Hz : 0x0BB8 demi-images par minute, au lieu de 0x0E10 (USA) ;
// son affichage (0x29614C, PROGRAM.004) divise aussi par 50 [vérifié : désassemblage PROGRAM.002 0x0600D05C-0x0600D11E et
// 0x0601C61E (seules différences du 002 avec le disque USA), PROGRAM.004 0x296140]. La DS tourne au rythme USA (60 Hz) : un
// appel sur 6 sauté (ACCROCHES_ROUTINE du générateur, disque européen seulement), le compte retombe sur le temps réel. Le compte
// arrivé à zéro (événement 0x0600FE82) peut attendre une image de plus.
#ifdef DISQUE_FAMILLE_EU
bool compte_a_rebours_50hz(void) {
	static uint8_t n;
	if (++n < 6)
		return true;
	n = 0;
	return false;
}
#endif

static void apres_retour_vertical(bool sprites) {
	// En tout premier : les deux seules écritures de la VRAM H (palettes étendues du bas). Pendant l'écriture le bas n'a plus de
	// palette : faite après les envois ci-dessous, elle tombe pendant l'affichage (ligne noire). Ne rien insérer avant.
	vdp2_rendu_palette_bas();  // NBG0 du bas (vdp2_rendu.c)
	carnet_palette();          // carnet (carnet.c)
	vdp2_rendu_carte_bas();    // carte du NBG0 du bas qui attendait sa palette (vdp2_rendu.c), pas de VRAM H
	palettes_lire();  // décalage de couleur lu avant toute écriture : images et palettes écrites ensuite le prennent (palettes.c)
	// Ordre de la fenêtre (lignes 192-214, docs/fx_palettes.md « Ordre au retour vertical ») : ce que la scène affichée à partir de
	// ce retour vertical dessine d'abord, le reste ensuite.
	// 1. Images des sprites demandées par cette scène (cases, Garian, effets) avec leur palette : le panneau est déjà envoyé avec la
	//    taille de l'image demandée, une copie remise montre une case à moitié copiée ou jamais servie. Pendant un fondu le
	//    décalage change à chaque retour vertical (0x0600C8D6 : 8 crans, 1 près du noir) : les palettes passées en premier
	//    prenaient une partie de la fenêtre, les cases des PNJ et du compagnon n'étaient plus finies tant que le fondu durait
	//    (sprites noirs : palette de la case restée au noir de la fermeture ; compagnon en morceaux au début de l'ouverture).
	if (sprites)
		sprites_vblank();
	// 2. Palettes déjà en VRAM qui suivent le fondu ou les palettes animées : sprites, puis le décor en tourniquet (repris au
	//    retour vertical suivant s'il n'a pas fini : une image de retard au plus sur une partie du décor).
	palettes_vblank();
	// 3. Textures du groupe de salles : le jeu les attend avant d'ouvrir le fondu (main.c envois), jamais pendant un fondu.
	salle_vblank();
	u32 h = cpuGetTiming();
	vdp2_rendu_vblank();   // RBG0 (ciel, mer) : registres par ligne, palettes, tuiles (vdp2_rendu.c)
#if PERF
	perf_affichage(cpuGetTiming() - h);
#else
	(void)h;
#endif
	carnet_image();   // carnet ouvert : fenêtre du jeu sur l'écran du bas, pendant le retour vertical (voir carnet.c)
}

// Cache disque de libfat : 8 pages de 4 Ko (16 dans libfat.a). Mesure perf.txt : 1er chargement +1,6 %, 060_00
// +3,8 %, autres chargements identiques ; choix d'Aru (docs/ram.md). g_dvmDefaultCachePages : symbole faible
// de libfat.a (dvm_calico.o), lu au montage de la carte (nitroFSInit).
extern unsigned g_dvmDefaultCachePages;

int main(int argc, char **argv) {
#if VIEWER
	(void)argc; (void)argv;
	return viewer_main();
#endif
	{
		g_dvmDefaultCachePages = 8;
#if PERF
		perf_cache_pages = g_dvmDefaultCachePages;
		perf_lancement = argc > 0 ? argv[0] : NULL;
#endif
	}
	bool nitro = nitroFSInit(NULL);
	if (nitro)
		logos_afficher();   // logos Climax / Sega, 2 s (images.c, choix d'Aru à la place des films de 0BOOT.BIN)
	videoSetMode(MODE_5_3D);   // mode 5 : BG2 en rotation (VDP2) sous la 3D du BG0
	// Écran du bas : fond noir (dialogue.c), texte de la console en gris (palette de la police, 4 bits par point)
	PrintConsole *console = consoleDemoInit();
	if (console->fontCurPal)   // la palette 0 est celle de la fenêtre de texte (dialogue.c)
		for (int i = 1; i < 16; i++)
			BG_PALETTE_SUB[console->fontCurPal * 16 + i] = RGB15(14, 14, 14);
#if ECRAN_SALLE   // reglages/debug.xml (debug.h)
	// Nom de la salle en gris foncé, ligne 1 (sous « XX FPS / XXK RAM ») : palette de police à part (les autres palettes de 16 couleurs
	// du bas ne servent pas : fenêtre de texte en palette 0, NBG0 et carnet en palettes étendues de la VRAM H)
	// fontCurPal = bits 12-15 de la case de carte (palette), pas un n° : capture d'Aru, compteur en blanc (251) et pas dans
	// le gris 14 écrit ci-dessus ; avec le n° 1 non décalé, la ligne de la salle était invisible (testé Aru)
	const u16 pal_texte = console->fontCurPal, num_texte = pal_texte >> 12, num_salle = num_texte == 1 ? 2 : 1;
	const u16 pal_salle = num_salle << 12;
	for (int i = 1; i < 16; i++)
		BG_PALETTE_SUB[num_salle * 16 + i] = RGB15(8, 8, 8);
#endif
	dialogue_init();
	rendu_init();
	vdp2_rendu_init();

	if (!nitro) {
		iprintf("NitroFS introuvable.\nLance la ROM depuis un\nemulateur ou un linker.\n");
		while (pmMainLoop())
			swiWaitForVBlank();
		return 0;
	}
	sauvegarde_init(argc, argv);
	if (!vdp2_reserver())   // réserve fixe de la VRAM VDP2, avant les autres réservations (vdp2.c)
		iprintf("Pas de place pour le VDP2\n");
	bool logique = saturn_init("nitro:/saturn/hi.bin", "nitro:/saturn/lo.bin");
	if (!son_init())   // RAM son partagée avec l'ARM7 : pilote PROGRAM.451, banque 486 (son.c, docs/son.md)
		iprintf("Son absent (nitro:/son)\n");
	if (!logique)
		iprintf("Logique Saturn absente :\nlance construire.bat\n");
	// Départ : état pris à l'entrée de l'init du jeu (0x0600CAF8, outils/commun/init_jeu.py). La 1re image de logique fait l'init, le
	// titre (menu de slots, sauvegarde.c) et l'entrée dans la salle (init du jeu traduite, lancée par corps_jeu, saturn_rt.c) ; la salle est chargée ensuite.
	u32 entrees_vues = salle_ram_entrees;   // entrées de salle du jeu (0x0601786C) dont le décor DS est construit

	static Sprites garian;
	static Personnage perso = {.image = 1, .x = 301, .y = 224, .z = 398, .miroir = false, .visible = true};
	OptionsRendu options = {.reperes = false, .personnage = NULL, .fx = false};
	options.fx = sprites_fx_charger("nitro:/fx.bin");
	if (sprites_charger(&garian, "nitro:/garian.dss")) {
		perso.sprites = &garian;
		options.personnage = &perso;
	}
	int attente = 0;   // retours verticaux depuis la dernière image du jeu
	u32 retours_temps = vdp2_retours;   // retours verticaux déjà comptés dans le temps de jeu (temps_de_jeu)
#if PERF
	bool charge_ds = false;   // la DS a chargé une salle pendant cette image de logique (perf.c)
	int attente_ds = -1;      // images sans rendu depuis le chargement (textures pas encore en VRAM), -1 : rien en attente
#endif

	cpuStartTiming(0);   // compteur de temps (timers 0 et 1)
	// Image entière (perf.c) : du retour vertical à l'attente suivante, tout compris (travail d'après retour vertical, logique ou
	// rendu, écran du bas). A = image de logique, B = image de rendu.
	u32 t_rv = cpuGetTiming(), t_vbl = 0;
	bool t_charge = false;
	// Écran du bas : seulement « XX FPS / XXK RAM », images montrées (scène 3D ou écran titre) sur la dernière seconde (docs/debug.md)
#if ECRAN_BAS
	u32 fps_debut = t_rv, fps_images = 0;
#if FRAMESKIP
	u32 jeu_images = 0;   // images du jeu sur la même seconde (saut d'images : « jeu / affichées FPS »)
#endif
#endif
	while (pmMainLoop()) {
		u32 t0 = cpuGetTiming(), t1 = t0;
		u32 retours_v0 = vdp2_retours;   // retour vertical qui ouvre l'image (V0)
		son_cd_avancer();   // anneau de la piste CD en avance sur la lecture (son.c)
		scanKeys();
		u32 held = keysHeld(), down = keysDown();
		// Temps de jeu : une fois par retour vertical passé depuis le dernier tour, comme l'interruption 0x0600C97A. Pas pendant le titre :
		// PROGRAM.506 garde les gestionnaires du jeu (0x06031280, SYS_GETSINT) et pose les siens (0x06031546 : 0x40 0x0603142C, 0x41
		// 0x060314B8, sans le temps), puis les remet en sortant (0x060313C0) [vérifié : désassemblage ; test Aru : 0:08 pour
		// 2:46 de jeu, temps du menu compté].
		if (logique)
			for (u32 v = vdp2_retours; retours_temps != v; retours_temps++)
				if (!saturn_titre_actif)
					temps_de_jeu();
#if CAPTURE_RAM || PERF
		if ((down & KEY_SELECT) && (held & KEY_L) && (held & KEY_R)) {   // L+R+Select : fichiers de diagnostic sur la SD (docs/debug.md)
#if CAPTURE_RAM
			saturn_ram_exporter();    // RAM Saturn, VDP2, compteurs de tuiles (fat:/ds_*.bin)
#endif
#if PERF
			perf_ecrire();   // journal de performance par salle
#endif
		}
#endif
#if CHEAT_OBJETS_CARNET
		// Triche (decompilation/outils/cheats.xml « objets_carnet ») : L+R+Start met 1 de chaque objet du carnet dans le stock 0x2FB0DC :
		// objets 0..37 et équipements 41..52. Pas 38, 39, 40 : leurs noms (0x294538 : n <= 39 -> entrée 0x4F + n, sinon n + 0x18,
		// table *0x293A4C) sont « 100 Points », « Not Carrying Item » et « None » [vérifié : table des noms de PROGRAM.004].
		// Monnaies des boutiques : +5 chocolats (objet 2),
		// ou +2 bouteilles (objet 3) si on a déjà 5 chocolats ou plus ; plafond 99 comme 0x29FFD4. Objets 2, 3, 4 = chocolat,
		// bouteille, 3e monnaie [vérifié : 0x2A6378 (o4 x 10 + o3 x 5 + o2), icônes de F081, Saturn « 5 chocolate » = 0x2FB010 = o2].
		// Aucun monstre capturé : seule la capture du jeu remplit 0x2FB0C4 (docs/parallels.md §4).
		if ((held & KEY_L) && (held & KEY_R) && (down & KEY_START)) {
			uint32_t m = rd8(0x002FB0DCu + 2) >= 5 ? 3 : 2;
			uint32_t n = rd8(0x002FB0DCu + m) + (m == 2 ? 5 : 2);
			wr8(0x002FB0DCu + m, n > 99 ? 99 : n);
			for (int o = 0; o < 53; o++)
				if ((o <= 37 || o >= 41) && !rd8(0x002FB0DCu + o)) wr8(0x002FB0DCu + o, 1);
		}
#endif
#if CHEAT_SAUVEGARDE_INSTANTANEE
		// Sauvegarde instantanée (decompilation/outils/cheats.xml) : R seul, au relâchement. L, Select ou Start tenus pendant l'appui l'annulent
		// (L+R+Select : diagnostic ; L+R+Start : triche des objets). La demande vaut pour la prochaine image du jeu (sauvegarde.c).
		static bool r_seul;
		if (down & KEY_R)
			r_seul = true;
		if (held & (KEY_L | KEY_SELECT | KEY_START))
			r_seul = false;
		if ((keysUp() & KEY_R) && r_seul) {
			r_seul = false;
			sauvegarde_instantanee_demander();
		}
#endif

		// Cadence du jeu : comme l'interruption de retour vertical 0x0600C88C, une image du jeu tous les *(u8)0x060FDC53 retours
		// verticaux : 2 en jeu (30 images par seconde), 8 du KO à l'état 6 des combats (ralenti, 0x0600E440 / 0x0600E464). Minimum 2
		// (écart DS) : la DS alterne logique et rendu (1 = pause système sur Saturn). docs/combats.md « Ralenti du KO ».
		u32 cadence = logique ? rd8(0x060FDC53u) : 2;
		// FX du Bilanium (037_01, NBG1 sans RBG0) : la Saturn y tombe à 20 images par seconde (extrait d'Aru, 2 images changées sur 3)
		// alors que 0x060FDC53 vaut 2. Le FX avance d'un pas par image du jeu, le bruitage 144 suit l'horloge du son : à 30 images/s
		// la commande 0 de « 9D 01 » le coupait après le 1er coup. 3 retours verticaux par image, du NBG1 seul jusqu'à la fin des
		// scripts d'effets (*0x2FB0C1 != 0). Choix d'Aru. docs/son.md « Explosion du Bilanium coupée ».
		static bool fx_bilanium;
		if (logique) {
			if (rd8(0x002FB0C1u))
				fx_bilanium = false;
			else if (vdp2_n1_seul())
				fx_bilanium = true;
			if (fx_bilanium && cadence == 2)
				cadence = 3;
		}
		int cad = cadence < 2 ? 2 : (int)cadence;
		bool image_jeu = ++attente >= cad;
		if (image_jeu) {
#if FRAMESKIP
			// Saut d'images : retard gardé (une image du jeu au plus en avance), sauf au titre (titre_dessiner suit attente == 1)
			attente = saturn_titre_actif || titre_ecran_actif() ? 0 : attente - cad > cad ? cad : attente - cad;
#else
			attente = 0;
#endif
		}
		// Arrivée en salle : la Saturn copie toutes les textures dans 0x0600DAFA avant de rendre la main, et n'ouvre le fondu
		// (0x0600CB48) qu'après. Sur DS, les textures partent en VRAM au retour vertical (salle_vblank, 27 à 29 images) : le jeu attend
		// ici, sans image ni pas de fondu, comme s'il était encore dans 0x0600DAFA. Sinon le fondu avançait pendant les envois, chaque
		// palette du décor prenait le pas du fondu de l'image où sa 1re texture partait, et la salle apparaissait par morceaux (C3).
		// Groupe entier : la Saturn a toute la carte en VRAM avant le fondu. Attendre la seule salle d'entrée laissait les voisines
		// partir pendant l'ouverture du fondu (décor sombre puis rattrapé d'un coup : 012_04 depuis 070_03, perf.txt d'Aru).
		bool envois = logique && salle && !salle_envois_finis() && !saturn_titre_actif;
		// Saut d'images (reglages/performances.xml, docs/performance.md « Saut d'images ») : une image du jeu encore due après
		// celle-ci (attente >= cad) = retard : cette image fait la logique sans le rendu. Crédit : + FRAMESKIP_FPS_MIN par image du
		// jeu, - 30 par image rendue ; à 30, l'image est rendue : FRAMESKIP_FPS_MIN images affichées par seconde au moins sur 30.
		bool sauter = false;
#if FRAMESKIP
		static int credit;
		if (logique && image_jeu && !envois && !saturn_titre_actif) {
			credit += FRAMESKIP_FPS_MIN;
			sauter = attente >= cad && credit < 30;
			if (!sauter)
				credit = credit > 30 ? credit - 30 : 0;
		}
#endif
		if (logique && image_jeu && !envois) {
			u32 pad = pad_prendre();                            // manette lue aux retours verticaux, aucun appui perdu
			// superSaut / modeClip (decompilation/outils/cheats.xml) : L n'est pas une touche du jeu (manette Saturn ci-dessus)
			triche_saut = CHEAT_SUPER_SAUT && (held & KEY_L) && (held & KEY_B);
			triche_clip = CHEAT_MODE_CLIP && (held & KEY_L);
			// wagonnet (decompilation/outils/cheats.xml) : Y (C de la Saturn, 0x0200) appuyé depuis l'image précédente du jeu
			static u32 pad_avant;
			triche_wagonnet = CHEAT_WAGONNET && (pad & ~pad_avant & 0x0200u);
			pad_avant = pad;
			pad |= carnet_pad();                                // carnet ouvert : appui du stylet sur la case choisie -> A
#if PERF
			perf_profil_image();
			u32 t_jeu = cpuGetTiming();
#endif
			saturn_image(pad);                                  // une image de la boucle du jeu 0x0600CB88 (changement de salle compris)
			sauvegarde_instantanee_oublier();                   // demande de R non prise pendant cette image (Garian pas libre) : perdue
#if PERF
			perf_ch[CH_JEU] = cpuGetTiming() - t_jeu;
#endif
			dialogue_image();                                   // fenêtre de texte du jeu recopiée sur l'écran du bas (si elle a changé)
			// Pas pendant le titre : son code (module 506) est dans le tampon de salle, que la salle écraserait (sortie du titre : 0x060305F8
			// charge la partie avant de rendre la main). La salle se charge dès que le titre est fini. docs/modules_a_la_demande.md
			// Salle entrée par le jeu (0x0600DAFA puis 0x0601786C, qui pose les entités du décor) : décor DS construit d'après elles.
			if (!saturn_titre_actif && salle_ram_entrees != entrees_vues && !fondu_fermeture()) {
				entrees_vues = salle_ram_entrees;
				// salle construite par le jeu (0x0601C6C2 peut changer 0x060FDD40 : 81 -> 93), pas 0x060FDD40
				u32 globale = salle_ram_globale >= 0 ? (u32)salle_ram_globale : rd16s(0x060FDD40u) & 0xFFFF;
#if PERF
				charge_ds = true;
				attente_ds = 0;
#endif
				t_charge = true;
				// Salle pas préparée et écran visible (script sans fondu, ex. 082_02 -> 082_00 hors du groupe) : noir avant la
				// construction, ouverture à la 1re image de la salle (vdp2_rendu.c lum_ds, choix d'Aru ; docs/chargeur_de_salle.md §9)
				if (!salle_preparee((int)globale) && !ecran_cache())
					vdp2_rendu_noir_chargement();
				if (!charger(rd8(0x060FDC51u), globale))   // échec (salle_echec, salle.h) : la salle n'est pas affichée
					vdp2_rendu_ouverture();                // pas de noir tenu sans salle à montrer
				// Textures pas encore en VRAM : salle_vblank va les écrire par-dessus celles de la salle quittée, alors que le moteur 3D
				// réaffiche la dernière scène envoyée à chaque image : ancienne géométrie avec les nouvelles textures (« textures qui
				// explosent » au rechargement de 037_01 après le Bilanium, vidéo d'Aru). La Saturn ne montre jamais ça :
				// 0x0600DAFA copie toutes les textures avant de rendre la main et le VDP1 garde son image. Scène vide envoyée ici (aucun
				// polygone depuis le dernier glFlush : le rendu de l'image vient après) : seul le fond reste jusqu'à salle_prete. Aux
				// portes, le fondu est déjà fermé (fondu_fermeture) : fond noir ou blanc, comme avant.
				if (salle && !salle_prete(salle))
					rendu_echanger();
				// envois recalculé : sinon le fondu 0x0600C8B6 plus bas avançait d'un pas dans l'image même du chargement, avant les textures
				envois = salle && !salle_envois_finis() && !saturn_titre_actif;
			}
		}
		// Salle entrée pendant une fermeture (0x0600CEEE puis 0x0600DAFA) : la Saturn lit le fond de la salle (PROGRAM.439 + k) sur le
		// CD pendant que le fondu avance (IRQ VBlank) et garde l'ancien fond à l'écran (dump Ymir FONDUMER : 021_02, COA -72, VRAM et
		// CRAM du RBG0 encore celles de la mer de 021_03). Sur DS le fond est écrit dans l'image même du début du fondu : l'afficheur
		// VDP2 garde l'image déjà posée jusqu'au noir (docs/fx_palettes.md « Fond gardé pendant la fermeture »).
		vdp2_rendu_geler(!saturn_titre_actif && fondu_fermeture() && salle_ram_entrees != entrees_vues);
		if (logique && image_jeu) {
			t1 = cpuGetTiming();
#if PERF
			perf_logique(t1 - t0, vdp2_temps_jeu, charge_ds);
			charge_ds = false;
#endif
		}
#if FRAMESKIP && ECRAN_BAS
		if (logique && image_jeu && !envois)
			jeu_images++;   // images du jeu faites (écran du bas)
#endif
		vdp2_temps_jeu = 0;
		if (logique && !envois) {
			action_replay();   // codes actifs écrits comme l'Action Replay depuis l'interruption 0x0600C830
			CALL_JEU(0x0600C8B6u);   // fondu de l'écran, fait sur Saturn par l'interruption de retour vertical (60 Hz)
			palettes_fondu_fin();   // palettes.c : écritures du fondu finies
			// Garian : relu après l'image de logique seulement (audit F3). Les acteurs ne sont plus relus : le rendu dessine la liste
			// VDP1 faite par la logique (liste_vdp1.c), qui contient déjà chaque objet affiché.
			if (image_jeu)
				saturn_lire(&perso);
		}

		carnet_toucher(held, down);
		// caméra : celle du jeu (rendu.c) ; touches L / R de la Saturn (pad_saturn)
		camera.cible[0] = perso.x;
		camera.cible[1] = perso.y + 32;   // secours seulement : cible de 0x06010D80 = Garian, y + 32
		camera.cible[2] = perso.z;

		// logique et rendu en alternance, 30 fois par seconde chacun : la logique tourne sur une image, le rendu de son résultat sur
		// la suivante (le moteur 3D de la DS réaffiche la dernière scène envoyée tant qu'aucun glFlush n'arrive). Chacun a ainsi ses
		// 16,7 ms ; les deux dans la même image débordaient (demi-vitesse en 021_02).
		if (salle_tampon_perdu) {   // le titre (module 506) a pris le tampon de salle : salle à recharger
			salle = NULL;
			salle_oublier();
			salle_tampon_perdu = false;
		}
		// salle_prete : textures de la salle pas encore toutes en VRAM (salle_vblank) -> la scène précédente reste affichée
		// salle entrée par le jeu mais pas encore construite (fondu au noir en cours) : la dernière image reste, assombrie par les palettes
		// Tranche : rendu juste après la logique, dans la même image (tranche de deux retours verticaux, voir plus bas).
		bool tranche = logique && image_jeu && !envois && !sauter;
		bool rendre = salle && salle_prete(salle) && (!logique || tranche)
		              && (saturn_titre_actif || salle_ram_entrees == entrees_vues);
		tranche = tranche && rendre;
#if PERF
		if (attente_ds >= 0) {
			if (salle && salle_prete(salle)) {
				perf_attente(attente_ds);
				attente_ds = -1;
			} else
				attente_ds++;
		}
#endif
		bool vue = rendre;   // image montrée (compteur FPS)
		int polys = rendre ? rendu_image(salle, &acteurs, &camera, &options) : 0;
		if (rendre)
			vdp2_rendu_ouverture();   // après un noir de chargement (vdp2_rendu_noir_chargement), sinon rien
		if (rendre && !tranche)
			rendu_echanger();
		if (!rendre && titre_ecran_actif() && (!logique || attente == 1)) {
			titre_dessiner();   // écran titre : fondu depuis le blanc des logos (titre_ecran.c)
			vue = true;
		}
#if PERF
		u32 t2 = cpuGetTiming();
		if (rendre)   // image de rendu (rendu_image ci-dessus)
			perf_rendu(t2 - t1, (u32)polys);
#endif
		// Écran du bas : FPS estimé = images montrées depuis fps_debut, ramenées à une seconde (33 514 ticks par ms), écrit une fois
		// par seconde. Pendant une image de chargement, la seconde s'allonge : le compte baisse d'autant.
#if ECRAN_BAS
		u32 t_e = cpuGetTiming();
		if (vue)
			fps_images++;
		if (t_e - fps_debut >= 33514000u) {
			u32 duree = t_e - fps_debut;
			(void)duree;
#if FRAMESKIP && ECRAN_FPS
			iprintf("\x1b[0;0H%2lu/%2lu FPS / %ldK RAM ", (unsigned long)((jeu_images * 33514000u + duree / 2) / duree),
			        (unsigned long)((fps_images * 33514000u + duree / 2) / duree), memoire_libre() / 1024);
#elif ECRAN_FPS
			iprintf("\x1b[0;0H%2lu FPS / %ldK RAM ", (unsigned long)((fps_images * 33514000u + duree / 2) / duree),
			        memoire_libre() / 1024);
#endif
#if FRAMESKIP
			jeu_images = 0;
#endif
#if ECRAN_SALLE
			// salle chargée (0x060FDD3E, résultat de 0x0601C5C0 ; 0x060FDD40 garde la salle demandée) -> entrée 0x06020348 + 8 x n :
			// +0 fichier de la carte - 8, +1 n° dans la carte ; _pX = Parallel (octet haut de 0x060FE77C : 0x80 I, 0x40 II, 0x20 III,
			// 0x10 IV, 0x08 V ; docs/parallels.md §1 bis)
			u32 o = A(0x06020348u) + 8 * (rd16s(0x060FDD3Eu) & 0xFFFF);
			u32 bits = rd8(0x060FE77Cu), p = bits & 0x80 ? 1 : bits & 0x40 ? 2 : bits & 0x20 ? 3 : bits & 0x10 ? 4 : bits & 0x08 ? 5 : 0;
			console->fontCurPal = pal_salle;
			if (p)
				iprintf("\x1b[1;0H%03lu_%02lu_p%lu ", (unsigned long)rd8(o) + 8, (unsigned long)rd8(o + 1), (unsigned long)p);
			else
				iprintf("\x1b[1;0H%03lu_%02lu_p? ", (unsigned long)rd8(o) + 8, (unsigned long)rd8(o + 1));
			if (saturn_pile_alerte())   // pile du jeu plus profonde que la mesure (saturn_rt.c PILE_JEU) : à remesurer
				iprintf("\x1b[1;11HPILE %lu ", (unsigned long)saturn_pile_max());
			console->fontCurPal = pal_texte;
#endif
			fps_debut = t_e;
			fps_images = 0;
		}
#else
		(void)vue;
#endif
		u32 t_attente = 0;   // attente du retour vertical du milieu d'une tranche, hors du temps de l'image
		// Tranche (docs/performance.md E1) : logique et rendu sont faits ; retour vertical du milieu (V1) attendu ici s'il n'est pas
		// encore passé, avec son travail sans les sprites ; passé pendant la logique ou le rendu, sa fenêtre de copie est finie et son
		// travail est sauté. Fondu 0x0600C8B6 une fois par retour vertical passé, comme l'interruption de la Saturn (60 Hz). glFlush
		// après V1 : la scène change au retour vertical suivant (V2), comme sans la tranche, et les cases des sprites y sont copiées.
		if (tranche) {
			if (vdp2_retours == retours_v0) {
				salle_pixels_preparer();
				u32 h = cpuGetTiming();
				while (vdp2_retours == retours_v0)   // compteur de vblank_irq : V1 arrivé depuis le test ci-dessus -> pas d'attente
					swiIntrWait(false, IRQ_VBLANK);   // false : retour immédiat si V1 a déjà eu lieu (threadIrqWait, calico)
				t_attente = cpuGetTiming() - h;
				apres_retour_vertical(false);
			}
			u32 n = vdp2_retours - retours_v0;
			for (u32 k = 0; k < n; k++) {
				action_replay();
				CALL_JEU(0x0600C8B6u);   // fondu de l'écran (retours verticaux V1.. de l'image)
				palettes_fondu_fin();   // palettes.c : écritures du fondu finies
			}
			rendu_echanger();
			attente += (int)n;   // cadence : retours verticaux déjà comptés depuis l'image du jeu (attente vaut 0 sans saut d'images)
		}
#if FRAMESKIP
		if (sauter) {   // image sans rendu : fondu et cadence pour chaque retour vertical passé pendant la logique, comme la tranche
			u32 n = vdp2_retours - retours_v0;
			for (u32 k = 0; k < n; k++) {
				action_replay();
				CALL_JEU(0x0600C8B6u);
				palettes_fondu_fin();   // palettes.c : écritures du fondu finies
			}
			attente += (int)n;
#if PERF
			perf_saut();
#endif
		}
		if (attente > 2 * cad)
			attente = 2 * cad;   // retard gardé : deux images du jeu au plus
#endif
		(void)t_attente;
		// Écran entièrement noir ou blanc (luminosité des deux écrans au bout, fondu fermé d'une porte : le jeu attend les textures)
		// : rien n'est visible, les banques A, B, F peuvent être écrites hors du retour vertical. Envois faits ici, tant qu'il en
		// reste, dans ENVOI_NOIR_TICKS ; le reste au retour vertical comme avant. docs/vram_textures.md « Envoi pendant le noir ».
		if (envois && ecran_cache()) {
			u32 h = cpuGetTiming();
			salle_noir = true;
			do {
				salle_pixels_preparer();
				salle_vblank();
			} while (!salle_envois_finis() && cpuGetTiming() - h < ENVOI_NOIR_TICKS);
			salle_noir = false;
		}
		salle_pixels_preparer();   // pixels des textures à envoyer au retour vertical (salle.c)
		u32 t_fin = cpuGetTiming();
		swiWaitForVBlank();
		{   // image entière (perf.c) : du retour vertical précédent (t_rv) à l'attente
			// tranche : image A = logique + rendu + travail de V1, sans l'attente de V1
			u32 h = cpuGetTiming();
#if PERF
			perf_image(logique && image_jeu, t_fin - t_rv - t_attente, t_vbl, t_charge);
#else
			(void)t_fin; (void)t_charge; (void)t1; (void)t_vbl;
#endif
			t_charge = false;
			t_rv = h;
		}
		apres_retour_vertical(true);
		t_vbl = cpuGetTiming() - t_rv;
		(void)polys;
	}
	return 0;
}
