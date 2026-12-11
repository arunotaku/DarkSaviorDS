// Écran titre PROGRAM.506 (lu en 0x06030000 par 0x0600D342, traduit : m506_ dans saturn_logique.c). Ce que la Saturn fait en
// matériel ou dans son BIOS et que le titre attend : docs/titre.md.
// - BIOS : SYS_SETUINT / GETUINT (table des vecteurs d'interruption en 0x06000000 + 4 n), SETSINT / GETSINT (SH-2 esclave,
//   0x06000400 + 4 n), CHGSCUIM / GETSCUIM (masque des interruptions du SCU).
// - Interruptions d'une image, faites aux points d'attente du titre (saturn_attente) : fin du retour vertical (0x41), fin du dessin
//   VDP1 (0x4D), début du retour vertical (0x40), dans cet ordre ; les DMA du SCU déclenchés par le retour vertical avant.
// - DMA du SCU (registres 0x25FE0000) : transfert direct ou par table, fait d'un coup, puis l'interruption de fin.
// - Manettes : lecture SMPC 0x06008E0C (interruption 0x41 du titre) -> pad de la DS en 0x0600BC50 (lu par 0x06005EAC).
// - Pas de carrousel 3D sur DS (choix d'Aru) : l'état 0 (choix de la mémoire par le carrousel) passe tout de suite à
//   l'état 1, mémoire interne (titre_image) ; le menu des sauvegardes est celui du jeu (fenêtres NBG0, états 1/2/4/5/8/9).
#include <stdio.h>
#include <string.h>

#include "saturn_rt.h"
#include "sauvegarde.h"
#include "titre.h"

// Fonctions du BIOS : adresses jamais traduites que saturn_service passe à titre_service (comme BUP_Init, sauvegarde.c).
#define BIOS_SETUINT 0x0007D800u    // *0x06000300 : vecteur r5 pour l'interruption r4
#define BIOS_GETUINT 0x0007D804u    // *0x06000304 : r0 = vecteur de l'interruption r4
#define BIOS_SETSINT 0x0007D810u    // *0x06000310 : idem pour le SH-2 esclave
#define BIOS_GETSINT 0x0007D814u    // *0x06000314
#define BIOS_CHGSCUIM 0x0007D844u   // *0x06000344 : masque = (masque & r4) | r5
#define BIOS_GETSCUIM 0x0007D848u   // *0x06000348 : r0 = masque

#define VECTEURS 0x06000000u        // table des vecteurs du SH-2 maître (VBR)
#define VECTEURS_ESCLAVE 0x06000400u

static uint32_t masque_scu = 0xBFFFu;   // IMS du SCU (bit n : interruption 0x40 + n masquée), valeur au démarrage du SCU
static uint32_t en_attente;              // IST du SCU : interruptions arrivées masquées, faites au démasquage

// Textes du menu (demande d'Aru). Table des textes de 506 en 0x06054CD4 [vérifié : 0x06033C3E, dump « MENU SAVE ON
// LOAD »] : [longueur 16 bits][caractères 16 bits][0], parcourue par les longueurs, donc gardées. Tous les textes sont dessinés une
// fois en caractères NBG0 au démarrage du menu (0x06033148) et l'écriture s'arrête au premier 0 (0x06033D90, largeur 0x06033CF8).
// - texte 5 « Begin » (bouton 0, haut Saturn) -> « Load » : il ouvre toujours le choix du slot.
// - texte 1 « Start game with data saved in the cartridge » (jamais montré sur DS : pas de cartouche) -> « Begin » du bouton de la
//   partie neuve. L'espace devant remplace le décalage de 3 px que 0x06032C1C ne donne qu'aux textes 5, 6, 16, 17 (espace = 4 px).
// ISO traduite (DSTrad) : table déplacée dans PROGRAM.004 en 0x2B6704 (littéral de 0x06033C3E en 0x06033C74), texte 5 « Jouer »
// gardé, texte 1 « Choisir une partie depuis la carte mémoire » -> « Début » ('[' = é dans la police française). Laissé long, ses
// caractères NBG0 débordaient sur ceux de la fenêtre du 2e slot (ligne « ...ne partie depuis la carte memoire », vu par Aru).
// Disque européen : mêmes textes que l'USA. Disque japonais : deux textes de moins devant (le menu 0x06032C1C compte depuis 3 et
// non 5 : 3 « 始める », 4 « 消す », 14 / 15 « はい » / « いいえ ») [vérifié : désassemblage PROGRAM.506 japonais 0x06032C0C, table
// 0x06059800] ; Load : texte 1 (cartouche) -> « ロード » (codes de la police du menu : kana dans l'ordre あいうえお depuis 0x2B,
// カタカナ depuis 0x62, ー 0x99, ゛ 0x9C posé devant sa lettre), Begin : texte 3, Erase : texte 4.
// Rien n'est changé si la table n'est ni celle du disque USA ni celle de l'ISO traduite (autre disque).
#define TEXTES_LITTERAL A(0x06033C74u)
#ifdef DISQUE_FAMILLE_JP
static uint32_t texte_load = 5, texte_erase = 6, texte_begin = 1;   // boutons de la DS (0x06033244)
#else
#define texte_load 5u
#define texte_erase 6u
#define texte_begin 1u
#endif
static void texte_ecrire(uint32_t a, const char *t) {
	for (; *t; t++, a += 2)
		wr16(a, (uint8_t)*t);
	wr16(a, 0);
}

static uint32_t texte_menu(uint32_t table, int n) {   // adresse de la longueur du texte n
	for (; n > 0; n--)
		table += (rd16s(table) & 0xFFFEu) + 4u;
	return table;
}

#ifdef DISQUE_FAMILLE_JP
static void texte_ecrire16(uint32_t a, const uint16_t *t, int n) {
	for (int k = 0; k < n; k++, a += 2)
		wr16(a, t[k]);
	wr16(a, 0);
}

static bool texte_commence16(uint32_t a, const uint16_t *t, int n) {
	if ((uint32_t)(rd16s(a) & 0xFFFF) < 2u * (uint32_t)n)
		return false;
	for (int k = 0; k < n; k++)
		if ((rd16s(a + 2 + 2 * k) & 0xFFFF) != t[k])
			return false;
	return true;
}
#endif

static bool texte_commence(uint32_t a, const char *t) {   // texte en a (longueur) commençant par t
	if ((uint32_t)(rd16s(a) & 0xFFFF) < 2u * strlen(t))
		return false;
	for (a += 2; *t; t++, a += 2)
		if (rd16s(a) != (uint8_t)*t)
			return false;
	return true;
}

static void textes_menu(void) {
	uint32_t table = rd32(TEXTES_LITTERAL);
	if (table != A(0x06054CD4u) && table != A(0x002B6704u))
		return;
	uint32_t t1 = texte_menu(table, 1), t5 = texte_menu(table, 5);
	if (texte_commence(t5, "Begin") && texte_commence(t1, "Start game")) {   // USA
		texte_ecrire(t5 + 2, "Load");
		texte_ecrire(t1 + 2, " Begin");
	} else if (texte_commence(t5, "Jouer") && texte_commence(t1, "Choisir")) {   // ISO traduite
		texte_ecrire(t1 + 2, " D[but");
	}
#ifdef DISQUE_FAMILLE_JP
	else {   // japonais : 1 « カートリッジ... », 3 « 始める »
		static const uint16_t CARTOUCHE[] = {0x67, 0x99, 0x75, 0x89}, COMMENCER[] = {0xE6, 0x4C, 0x53};
		static const uint16_t LOAD[] = {0x20, 0x8C, 0x99, 0x9C, 0x75};   // « ロード » (espace : décalage des autres boutons)
		if (texte_commence16(t1, CARTOUCHE, 4) && texte_commence16(texte_menu(table, 3), COMMENCER, 3)) {
			texte_ecrire16(t1 + 2, LOAD, 5);
			texte_load = 1;
			texte_erase = 4;
			texte_begin = 3;
		}
	}
#endif
}

// --- Générique PROGRAM.505 (module traduit, mêmes services que le titre : BIOS, interruptions, DMA du SCU) ---
// Son pilote SMPC est remplacé : 0x060922CC (init) ne fait rien, 0x060923A8 (mise à jour) range le pad de la DS dans la table
// 0x060AD930 [vérifié : 0x06092438-0x0609244A] : mot = ~(octet 0 << 8 | octet 1) des données SMPC, donc bits à 1 = enfoncé comme
// saturn_pad (0x0400 = A : sortie du générique, 0x060905AC / 0x06090516).
static void interruption(unsigned n);
static void dma_declenches(uint32_t declencheur);
static bool credits_en_cours;
bool credits_actif(void) { return credits_en_cours; }

void credits_debut(void) {
	wr32(0x06000300u, BIOS_SETUINT);
	wr32(0x06000304u, BIOS_GETUINT);
	wr32(0x06000310u, BIOS_SETSINT);
	wr32(0x06000314u, BIOS_GETSINT);
	wr32(0x06000344u, BIOS_CHGSCUIM);
	wr32(0x06000348u, BIOS_GETSCUIM);
	masque_scu = 0xBFFFu;
	en_attente = 0;
	credits_en_cours = true;
}

void credits_fin(void) {
	credits_en_cours = false;
}

// Une image du générique : mêmes interruptions que le titre (0x41 manette, 0x4D, 0x40 compteur d'images 0x06093ED4).
void credits_image(void) {
	dma_declenches(1);
	interruption(0x41);
	interruption(0x4D);
	dma_declenches(0);
	interruption(0x40);
}

void titre_bios(void) {
	wr32(0x06000300u, BIOS_SETUINT);
	wr32(0x06000304u, BIOS_GETUINT);
	wr32(0x06000310u, BIOS_SETSINT);
	wr32(0x06000314u, BIOS_GETSINT);
	wr32(0x06000344u, BIOS_CHGSCUIM);
	wr32(0x06000348u, BIOS_GETSCUIM);
	sauvegarde_bios();
	textes_menu();
}

// Interruption n du SCU : son vecteur est appelé si elle n'est pas masquée (sinon gardée pour le démasquage), sur la pile en
// cours, registres du code interrompu gardés.
static void interruption(unsigned n) {
	if ((masque_scu >> (n - 0x40)) & 1) {
		en_attente |= 1u << (n - 0x40);
		return;
	}
	en_attente &= ~(1u << (n - 0x40));
	uint32_t f = rd32(VECTEURS + 4 * n);
	if (!f)
		return;
	uint32_t r[16], t = T, gbr = GBR, pr = PR, macl = MACL, mach = MACH, m = SR_M, q = SR_Q;
	memcpy(r, R, sizeof(r));
	R[15] = (R[15] - 0x40u) & ~3u;
	call_static(f);
	memcpy(R, r, sizeof(r));
	T = t; GBR = gbr; PR = pr; MACL = macl; MACH = mach; SR_M = m; SR_Q = q;
}

// --- DMA du SCU : niveau k en 0x25FE0000 + 0x20 k : +0 lecture, +4 écriture, +8 nombre d'octets, +0xC pas (bit 8 : lecture +4,
// bits 0-2 : écriture +0/2/4/8...), +0x10 activation (bit 8) et départ (bit 0), +0x14 mode (bit 24 : par table, bits 0-2 :
// déclencheur, 0 = début du retour vertical, 1 = fin, 7 = bit de départ).
static uint32_t scu_reg[3][8];

static void copier(uint32_t src, uint32_t dst, uint32_t n, uint32_t pas) {
	uint32_t pas_l = (pas & 0x100u) ? 4 : 0, pas_e = (pas & 7) ? 1u << (pas & 7) : 0;
	if (pas_l == 4 && (pas_e == 2 || pas_e == 4)) {   // copie suivie (cas courant)
		for (uint32_t i = 0; i < n; i++)
			wr8(dst + i, rd8(src + i));
		return;
	}
	for (uint32_t i = 0; i < n; i += 2)               // par mots de 16 bits : lecture fixe (mot long répété) ou écritures espacées
		wr16(dst + (i / 2) * pas_e, rd16s(src + (pas_l ? i : (i & 2))) & 0xFFFFu);
}

static void dma(unsigned k) {
	uint32_t *g = scu_reg[k];
	if (g[5] & 0x01000000u) {   // par table : (nombre, destination, source), bit 31 de la source = dernière entrée
		for (uint32_t t = g[1] & 0x07FFFFFFu;; t += 12) {
			uint32_t n = rd32(t), d = rd32(t + 4), s = rd32(t + 8);
			copier(s & 0x07FFFFFFu, d & 0x07FFFFFFu, n & 0xFFFFFu, g[3]);
			if (s & 0x80000000u)
				break;
		}
	} else {
		uint32_t n = g[2] & (k ? 0xFFFu : 0xFFFFFu);
		copier(g[0] & 0x07FFFFFFu, g[1] & 0x07FFFFFFu, n ? n : (k ? 0x1000u : 0x100000u), g[3]);
	}
	interruption(0x4B - k);   // fin du DMA de niveau k
}

void scu_ecrire(uint32_t a, uint32_t v, int taille) {
	uint32_t o = (a & 0x0FFFFFFFu) - 0x05FE0000u;
	unsigned k = o / 0x20, i = (o & 0x1F) / 4;
	if (i > 5)
		return;
	if (taille == 4)
		scu_reg[k][i] = v;
	else if (taille == 2)
		scu_reg[k][i] = (o & 2) ? (scu_reg[k][i] & 0xFFFF0000u) | (v & 0xFFFFu) : (scu_reg[k][i] & 0xFFFFu) | (v << 16);
	else
		return;
	if (i == 4 && (v & 0x101u) == 0x101u && (scu_reg[k][5] & 7) == 7)   // départ par le bit 0
		dma(k);
}

static void dma_declenches(uint32_t declencheur) {   // DMA activés en attente d'un retour vertical
	for (unsigned k = 0; k < 3; k++)
		if ((scu_reg[k][4] & 0x100u) && (scu_reg[k][5] & 7) == declencheur)
			dma(k);
}

// Choix d'Aru : pas de carrousel (état 0, 0x060308D0). Après son premier tour (mise en place), choix 0 = mémoire
// interne (0x06036634) et état 1 (0x06030BE4 : menu des sauvegardes du jeu). B dans l'état 1 ramène à l'état 0, donc ici à l'état 1.
#define ETAT A(0x06036630u)
#define CHOIX A(0x06036634u)
#define BOUTON A(0x0603663Cu)   // bouton du jeu : 0 = haut (Load sur DS), 1 = bas (Erase)

// Trois boutons sur DS (demande d'Aru) : Load (bouton 0 du jeu), Begin (ajout DS : partie neuve), Erase (bouton 1).
// Begin laisse le bouton 0 du jeu : A passe à l'état 4 (choix du slot) comme Load, puis titre_image saute à l'état 10 (sortie),
// où 0x060305F8 (titre_service) lance la partie neuve sans slot.
static int choix = TITRE_LOAD;
static bool nouvelle;   // Begin validé : partie neuve à la sortie
int titre_choix(void) { return choix; }

void titre_image(void) {
	static uint32_t avant = 0xFFFFFFFFu;
	if (rd32(ETAT) == 0) {
		wr32(CHOIX, 0);
		wr32(ETAT, 1);
	}
	uint32_t e = rd32(ETAT);
	if ((e == 1 || e == 2) && e != avant) {   // entrée dans le menu : le jeu remet le bouton 0 (0x06030C88)
		choix = TITRE_LOAD;
		nouvelle = false;
	}
	if (e == 4 && nouvelle)   // Begin : pas de choix du slot
		wr32(ETAT, 10);
	avant = rd32(ETAT);
	dma_declenches(1);
	interruption(0x41);   // fin du retour vertical (titre : 0x060314B8, manettes)
	interruption(0x4D);   // fin du dessin VDP1 (0x06031518)
	dma_declenches(0);
	interruption(0x40);   // début du retour vertical (0x0603142C : drapeau d'image, compteur, registres VDP2)
}

// Comme 0x060331D0 [vérifié désassemblage], avec le texte en paramètre et le surlignage choisi par la DS : couleur 0x060366A4
// = 0x1000 si surligné, cadre 0x06032A10 (x, y, x + 8, y + 3 en mots sur la pile), texte 0x06032D80(n, x + 2, y + 1), couleur 0.
static void bouton(uint32_t texte, uint32_t x, uint32_t y, bool surligne) {
	if (surligne)
		wr16(A(0x060366A4u), 0x1000);
	R[15] -= 8;
	wr16(R[15], x);
	wr16(R[15] + 2, y);
	wr16(R[15] + 4, x + 8);
	wr16(R[15] + 6, y + 3);
	R[4] = R[15];
	call_static(A(0x06032A10u));
	R[15] += 8;
	R[4] = texte;
	R[5] = x + 2;
	R[6] = y + 1;
	call_static(A(0x06032D80u));
	wr16(A(0x060366A4u), 0);
}

bool titre_service(uint32_t a) {
	switch (a) {
	case A(0x060922CC):   // générique : init du pilote SMPC (rien à préparer sur DS)
		return true;
	case A(0x060923A8):   // générique : lecture des manettes -> table 0x060AD930 (port 1 = pad de la DS, port 2 vide)
		wr16(A(0x060AD930u), saturn_pad & 0xFFFFu);
		wr16(0x060AD932u, 0);
		return true;
	case BIOS_SETUINT:
		wr32(VECTEURS + 4 * (R[4] & 0x7F), R[5]);
		return true;
	case BIOS_GETUINT:
		R[0] = rd32(VECTEURS + 4 * (R[4] & 0x7F));
		return true;
	case BIOS_SETSINT:
		wr32(VECTEURS_ESCLAVE + 4 * (R[4] & 0x7F), R[5]);
		return true;
	case BIOS_GETSINT:
		R[0] = rd32(VECTEURS_ESCLAVE + 4 * (R[4] & 0x7F));
		return true;
	case BIOS_CHGSCUIM: {
		masque_scu = (masque_scu & R[4]) | R[5];
		for (unsigned b = 0; b < 16; b++)   // interruptions en attente démasquées : faites maintenant
			if (en_attente & ~masque_scu & (1u << b))
				interruption(0x40 + b);
		return true;
	}
	case BIOS_GETSCUIM:
		R[0] = masque_scu;
		return true;
	case A(0x06008D30):   // init SMPC des manettes : rien à préparer sur DS
		return true;
	case A(0x06008E0C):   // lecture SMPC des manettes : port 1 = pad de la DS (bits à 1 = enfoncé, comme 0x06008E0C les range)
	{
		// Begin et Erase côte à côte sur DS (maquette d'Aru) : dans les états 1 et 2, gauche / droite de la DS = haut / bas
		// Saturn (0x06030C7C : haut = Begin, bas = Erase), haut / bas ignorés. Puis le stylet (titre_ecran.c).
		// Trois boutons : gauche / droite déplacent le choix de la DS (Load, Begin, Erase) ; à chaque déplacement le jeu
		// reçoit haut (Load, Begin) ou bas (Erase) une image, ce qui redessine les boutons (0x06033244) et joue son bruit.
		static uint16_t avant;
		uint16_t p = saturn_pad | titre_tactile();
		uint16_t neuf = p & ~avant;
		avant = p;
		uint32_t e = rd32(ETAT);
		if (e == 1 || e == 2) {
			uint16_t q = p & ~0xF000u;
			int c = choix;
			if ((neuf & 0x4000u) && choix > TITRE_LOAD)
				choix--;
			if ((neuf & 0x8000u) && choix < TITRE_ERASE)
				choix++;
			if (choix != c)
				q |= choix == TITRE_ERASE ? 0x2000u : 0x1000u;
			if ((neuf & 0x0600u) && choix == TITRE_BEGIN)   // A ou C sur Begin
				nouvelle = true;
			p = q;
		}
		wr16(A(0x0600BC50u), p);
	}
		return true;
	case A(0x060316C8):   // calcul du carrousel 3D (pas de carrousel sur DS) : rien
		return true;
	case 0x0603076C:   // tâche du fondu d'entrée du menu (r4 = tâche) : pas de fondu sur DS (choix d'Aru : seul le fondu
		// blanc des logos reste). Valeurs de fin de 0x0603076C tout de suite [vérifié désassemblage] : décalage de couleur 0x0606BBE8..EC
		// à 0, mosaïque 0x0606BBC8 à 0, tâche finie (+16 = -1). Le fondu de sortie vers le jeu (état 10, 0x060310F4) reste.
		wr16(A(0x0606BBE8u), 0);
		wr16(A(0x0606BBEAu), 0);
		wr16(A(0x0606BBECu), 0);
		wr16(A(0x0606BBC8u), 0);
		wr32(R[4] + 16, 0xFFFFFFFFu);
		return true;
	case A(0x06030F38): {   // « Are you sure » de l'effacement (états 8 / 9) : effacement sans confirmation (choix d'Aru).
		// Comme 0x06030F38 avec Yes [vérifié désassemblage] : slot vide (0x06030082 = 0) -> 2 ; sinon effacement 0x060300F0(slot),
		// son 0x06030178(1), -> 1. Résultat non nul : l'appelant revient à l'état 1 / 2.
		uint32_t slot = rd32(A(0x06036638u));
		R[4] = slot;
		call_static(0x06030082u);
		if (R[0]) {
			R[4] = slot;
			call_static(0x060300F0u);
			R[4] = 1;
			call_static(0x06030178u);
			R[0] = 1;
		} else
			R[0] = 2;
		return true;
	}
	case A(0x06033244):   // boutons du menu (jeu : Begin (0, 7) et Erase (0, 11) par 0x060331D0, puis carte vers la VRAM 0x06032AC4).
		// DS : Load (texte 5), Erase (texte 6) aux mêmes places, Begin (texte 1) en (0, 15), surlignés selon le choix de la DS
		// (japonais : 1, 4, 3 ; textes_menu).
		if (rd32(BOUTON) == 1)
			choix = TITRE_ERASE;
		else if (choix == TITRE_ERASE)
			choix = TITRE_LOAD;
		bouton(texte_load, 0, 7, choix == TITRE_LOAD);
		bouton(texte_erase, 0, 11, choix == TITRE_ERASE);
		bouton(texte_begin, 0, 15, choix == TITRE_BEGIN);
		call_static(A(0x06032AC4u));
		return true;
	case 0x060305F8: {   // sortie vers le jeu (état 10) [vérifié désassemblage] : slot occupé (0x06030082) -> chargement 0x060300D4,
		// sinon partie neuve 0x06030062(slot, *0x002FBA14) ; puis 0x002FB005 = (0x06030128 != 0), 0x06030120 ; r0 = résultat.
		// Begin de la DS : partie neuve avec r5 = 1 (chemin du jeu sans slot : 0x2A0822 n'écrit ni 0x2A7786 ni le fichier par
		// 0x2A0754), aucune sauvegarde touchée.
		uint32_t slot = rd32(A(0x06036638u)), r8;
		if (nouvelle) {
			nouvelle = false;
			R[4] = slot;
			R[5] = 1;
			call_static(0x06030062u);
			r8 = 0;
		} else {
			R[4] = slot;
			call_static(0x06030082u);
			r8 = R[0];
			R[4] = slot;
			if (r8 == 0) {
				R[5] = rd8(0x002FBA14u);
				call_static(0x06030062u);
			} else {
				call_static(0x060300D4u);
				r8 = R[0];
			}
		}
		wr8(0x002FB005u, 0);
		call_static(0x06030128u);
		if (R[0])
			wr8(0x002FB005u, 1);
		call_static(0x06030120u);
		R[0] = r8;
		return true;
	}
	case A(0x06031C90):   // copie de la liste VDP1 (0x0606051C) et des tables de Gouraud (0x0606451C) vers le VDP1 : pas de carrousel sur
		// DS, rien n'est copié ; seuls les compteurs de commandes (0x06036694) et de tables (0x06036698) sont remis à 0 comme à la fin
		// de 0x06031C90 [vérifié désassemblage].
		wr32(A(0x06036694u), 0);
		wr32(A(0x06036698u), 0);
		return true;
	default:
		return false;
	}
}

