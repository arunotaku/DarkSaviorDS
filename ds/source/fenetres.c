// Système de fenêtres du jeu (PROGRAM.004) hors carnet, et aiguillage des fenêtres vers les écrans de la DS. docs/fenetres.md
// Chaîne Saturn [vérifié : désassemblage PROGRAM.004, dump Ymir « A ROLE PLAYING FABLE »] :
//  - fenêtre parente 0x2D0160 (+0 largeur 64, +4 hauteur 30, +8 carte NBG0 0x25E7C000, +C tampon 0x2D047C, +18 bit 0x80 : à
//    recopier en entier), créée par 0x2938D6 (exécutée sur DS, saturn_rt.c) ;
//  - liste 0x2D014C (+0 fenêtre parente, +4 premier enfant, +8 / +C lignes à refaire, +10 bit 0x80 : tout refaire) ;
//  - enfant (+0 x, +4 y, +8 largeur, +C hauteur, +10 dessin, +14 argument, +18 bit 0x40 : montré, +1C suivant) : chaque enfant
//    montré se dessine dans le tampon, puis le tampon est recopié dans la carte NBG0 (une seule carte pour toutes les fenêtres) ;
//  - à chaque image, boucle du jeu 0x0600CC06 : *0x29200C = 0x293B34 (gestionnaire), puis 0x0600CC16 : *0x292010 = 0x2942B8
//    (composition 0x2A663C -> 0x2A6594 -> dessins des enfants, copie 0x2A4DD8).
// Sur DS, hors carnet et hors écran titre, ces routines étaient des appels vides (call_static : mode système seulement) : carte
// NBG0 vide, pas de titrage. Ici : elles sont exécutées comme sur Saturn ; la fenêtre de texte n'est pas composée dans la carte,
// dialogue.c recopie son bitmap sur l'écran du bas.
#include <nds.h>

#include "fenetres.h"
#include "reglages_titrages.h"
#include "saturn_rt.h"

#define LISTE A(0x002D014Cu)   // liste des enfants de la fenêtre parente 0x2D0160 (calque NBG0)
#define ETAT  0x002D0000u   // état du système de fenêtres

// --- Aiguillage : écran de la DS de chaque enfant de la liste 0x2D014C ---
// ECRAN_HAUT : dessiné dans la carte NBG0, montrée sur l'écran du haut par vdp2_rendu.c (comme sur Saturn).
// ECRAN_BAS  : pas dessiné dans la carte NBG0 ; un module de la DS l'affiche sur l'écran du bas (aujourd'hui : dialogue.c).
// Exception [limite] : pendant le défilement du texte (0x2947D0 -> 0x29419C), 0x2942B8 est appelé en mode système, sans aiguillage.
// Un enfant absent du tableau est en haut. Déplacer une fenêtre = changer sa ligne (et, pour le bas, écrire son afficheur :
// docs/fenetres.md). Adresses relevées dans la liste du dump « A ROLE PLAYING FABLE » (dessin = +10 de l'enfant).
typedef enum { ECRAN_HAUT, ECRAN_BAS } Ecran;
static const struct {
	uint32_t enfant, dessin;
	Ecran ecran;
} AIGUILLAGE[] = {
	{A(0x002D01B0u), A(0x0029670Cu), ECRAN_BAS},    // fenêtre de texte (dialogues, panneaux, objets) : bitmap 0x2D01D8 recopié par dialogue.c [vérifié]
	{A(0x002D03B4u), A(0x00295B10u), ECRAN_HAUT},   // titrages (« A ROLE-PLAYING FABLE »...), lancés par 0x295B80 [vérifié]
	{A(0x002D017Cu), A(0x00294C98u), ECRAN_HAUT},   // barre de vie (0x294C98 -> 0x295078) [supposé]
	{A(0x002D040Cu), A(0x0029614Cu), ECRAN_HAUT},   // rôle non vérifié (animé par 0x296600)
	{A(0x002D026Cu), A(0x00296C84u), ECRAN_HAUT},   // pages du gestionnaire 0x29839C : carnet, écrans de combat F0xx (0x29DAE0) [vérifié]
	{A(0x002D03E8u), A(0x00295E0Cu), ECRAN_HAUT},   // logo PAUSE (Start ; montré par 0x296080 quand 0x2FB029 ≠ 0) [vérifié : désassemblage]
	{A(0x002D0430u), A(0x0029DFECu), ECRAN_HAUT},   // rôle non vérifié
};

static Ecran ecran_de(uint32_t enfant) {
	for (unsigned i = 0; i < sizeof(AIGUILLAGE) / sizeof(AIGUILLAGE[0]); i++)
		if (AIGUILLAGE[i].enfant == enfant)
			return AIGUILLAGE[i].ecran;
	return ECRAN_HAUT;
}

// Composition du NBG0 aiguillée : 0x2942B8 appelé par fenetres_service. Pendant sa composition 0x2A663C (ACCROCHES_DS du
// générateur : L_002942C4 avant, L_002942CC après), les enfants montrés aiguillés vers l'écran du bas sont masqués (bit 0x40 de +0x18
// effacé) : 0x2A6594 ne dessine pas ce qui n'est pas montré. Le bit est remis juste après, pour ceux-là seulement.
static bool aiguiller_composition;
static uint32_t masques[sizeof(AIGUILLAGE) / sizeof(AIGUILLAGE[0])];
static unsigned nb_masques;

void fenetres_masquer_bas(void) {
	nb_masques = 0;
	if (!aiguiller_composition)
		return;
	for (uint32_t c = rd32(LISTE + 4); c && nb_masques < sizeof(masques) / sizeof(masques[0]); c = rd32(c + 0x1C))
		if ((rd8(c + 0x18) & 0x40) && ecran_de(c) != ECRAN_HAUT) {
			wr8(c + 0x18, rd8(c + 0x18) & ~0x40u);
			masques[nb_masques++] = c;
		}
}

void fenetres_demasquer_bas(void) {
	for (unsigned i = 0; i < nb_masques; i++)
		wr8(masques[i] + 0x18, rd8(masques[i] + 0x18) | 0x40u);
	nb_masques = 0;
}

// --- Affichage : où la DS montre les fenêtres dessinées dans la carte NBG0 (enfants ECRAN_HAUT de l'aiguillage) ---
// Un enfant qui a un rectangle (+0..+C) est montré en haut, à sa place Saturn ramenée dans l'écran DS. Certains n'en ont pas
// (+0..+C = -1) et dessinent à des cases fixes de la carte : leur zone vient du code du jeu, et leur place DS de la maquette
// d'Aru (barre de vie à gauche et timer à droite en haut de l'écran du bas, dialogues dessous). Un enfant sans
// rectangle ni zone n'est pas montré [à vérifier : 0x2D0430].
// Pivot central en px (reglages/titrages.xml) -> case de 8 px la plus proche, fenêtre de l cases de large.
#define CASE_X(px, l) ((((px) - (l) * 4 + 4) / 8) < 0 ? 0 : (((px) - (l) * 4 + 4) / 8))
#define CASE_Y(px, h) ((((px) - (h) * 4 + 4) / 8) < 0 ? 0 : (((px) - (h) * 4 + 4) / 8))
// Mode : la barre de vie (0x294C98) dessine le HUD de jeu 0x295078 si +0x2C de l'enfant ≠ 0, le HUD de combat 0x294CBC (deux
// combattants) si +0x2C = 0 [vérifié : désassemblage, dumps « 1 », COMBAT_DEBUT COMBAT, COMBAT RESULTATS].
// AJOUTER OU DÉPLACER UNE FENÊTRE : suivre docs/affichage_ds.md §5 point par point AVANT de coder (zone, ligne XML +
// reglages_titrages.py, B_CASES, chevauchements, exclusion de actif() de carnet.c pour une page du système).
enum { TOUJOURS, HORS_COMBAT, COMBAT, PAGE_COMBAT, PAGE_BOUTIQUE, PAGE_PORTRAIT, CAMERA_L, CAMERA_R };
// Écrans d'une zone, d'après `ecran` de reglages/titrages.xml : 0 bas, 1 haut, 2 les deux (inscriptions de combat : barres de
// vie, écrans de combat, PAUSE ; reglages_titrages.py refuse 2 ailleurs). Les deux : même carte NBG0, même pivot sur chaque
// écran ; en haut, cases de la fenêtre A (réserve du NBG0, vdp2_rendu.c), en bas, cases du NBG0 du bas (B_CASES)..
#define M_BAS 1
#define M_HAUT 2
#define ECRANS(v) ((v) == 0 ? M_BAS : (v) == 1 ? M_HAUT : M_BAS | M_HAUT)
static const struct {
	uint32_t enfant;
	Fenetre_rect z;
	uint8_t ecrans;   // M_BAS, M_HAUT ou les deux
	uint8_t mode;
	Fenetre_rect sans;   // cases retirées de z (l = 0 : aucune) : celles d'une autre zone du même enfant, placée à part
} ZONES[] = {
	// barre de vie : lignes 2-5 refaites à chaque image (0x293E46 -> 0x2A66FA) [vérifié : désassemblage], colonnes 3-18
	// [vérifié : cartes NBG0 des dumps AIEBLEU, AVANT CLEF, BRULE, PENDANT VIANDE, TACHEROUGEPONT, YUMMY]
	// Portrait de la barre : 3 x 3 cases colonnes 3-5, lignes 3-5 (Garian), colonnes 38-40, lignes 3-5 (ennemi), sans case commune
	// avec la barre (le cadre de la ligne 2 passe au-dessus) [vérifié : cartes NBG0 des dumps AIEBLEU, BRULE, YUMMY, 1, COMBAT_DEBUT
	// COMBAT, COMBAT RESULTATS] : retiré de la zone de la barre (sans) et placé par sa propre ligne de titrages.xml.
	// Encoche : le portrait recouvre le bord de la barre (lignes 3-4 : col. 4-5 en jeu, col. 5 en combat, col. 38 pour l'ennemi) ;
	// une fois le portrait déplacé, ces cases sont refaites avec les caractères du cadre du jeu (REMPLACE, demande d'Aru),
	// et le portrait passe après la barre (ordre de ZONES : une zone suivante recouvre la précédente).
	// Zone de la barre = ses seules cases (pivot = centre de la barre, sans la colonne vide du portrait ; avant : col. 3-18,
	// la barre ne pouvait pas aller plus à gauche que 8 px en jeu, 16 px en combat) : en jeu col. 4-18 lig. 2-4, en combat Garian
	// col. 5-19 lig. 2-5 (ligne 5 : col. 6-7), ennemi col. 24-38 lig. 2-4 [vérifié : mêmes dumps].
	{A(0x002D017Cu), {4, 2, 15, 3, CASE_X(REG_BARRE_DE_VIE_X, 15), CASE_Y(REG_BARRE_DE_VIE_Y, 3)}, ECRANS(REG_BARRE_DE_VIE_ECRAN), HORS_COMBAT, {3, 3, 3, 3, 0, 0}},
	{A(0x002D017Cu), {4, 3, 2, 2, CASE_X(REG_BARRE_DE_VIE_X, 15), CASE_Y(REG_BARRE_DE_VIE_Y, 3) + 1, 1}, ECRANS(REG_BARRE_DE_VIE_ECRAN), HORS_COMBAT},
	{A(0x002D017Cu), {3, 3, 3, 3, CASE_X(REG_PORTRAIT_BARRE_DE_VIE_X, 3), CASE_Y(REG_PORTRAIT_BARRE_DE_VIE_Y, 3)}, ECRANS(REG_PORTRAIT_BARRE_DE_VIE_ECRAN), HORS_COMBAT},
	// combat : Garian colonnes 3-19, ennemi colonnes 24-40, lignes 2-5 [vérifié : cartes NBG0 des dumps « 1 », COMBAT_DEBUT COMBAT,
	// COMBAT RESULTATS] ; 320 px ne tiennent pas dans 256 : deux blocs placés séparément (reglages/titrages.xml)
	// Barre de Garian en combat (HUD 0x294CBC, autre dessin que celui du jeu 0x295078) : réglages à part, « Barre de vie combat »
	// et « Portrait barre de vie combat ».
	{A(0x002D017Cu), {5, 2, 15, 4, CASE_X(REG_BARRE_DE_VIE_COMBAT_X, 15), CASE_Y(REG_BARRE_DE_VIE_COMBAT_Y, 4)}, ECRANS(REG_BARRE_DE_VIE_COMBAT_ECRAN), COMBAT, {3, 3, 3, 3, 0, 0}},
	{A(0x002D017Cu), {5, 3, 1, 2, CASE_X(REG_BARRE_DE_VIE_COMBAT_X, 15), CASE_Y(REG_BARRE_DE_VIE_COMBAT_Y, 4) + 1, 2}, ECRANS(REG_BARRE_DE_VIE_COMBAT_ECRAN), COMBAT},
	{A(0x002D017Cu), {3, 3, 3, 3, CASE_X(REG_PORTRAIT_BARRE_DE_VIE_COMBAT_X, 3), CASE_Y(REG_PORTRAIT_BARRE_DE_VIE_COMBAT_Y, 3)}, ECRANS(REG_PORTRAIT_BARRE_DE_VIE_COMBAT_ECRAN), COMBAT},
	{A(0x002D017Cu), {24, 2, 15, 3, CASE_X(REG_BARRE_DE_VIE_ENNEMI_X, 15), CASE_Y(REG_BARRE_DE_VIE_ENNEMI_Y, 3)}, ECRANS(REG_BARRE_DE_VIE_ENNEMI_ECRAN), COMBAT, {38, 3, 3, 3, 0, 0}},
	{A(0x002D017Cu), {38, 3, 1, 2, CASE_X(REG_BARRE_DE_VIE_ENNEMI_X, 15) + 14, CASE_Y(REG_BARRE_DE_VIE_ENNEMI_Y, 3) + 1, 3}, ECRANS(REG_BARRE_DE_VIE_ENNEMI_ECRAN), COMBAT},
	{A(0x002D017Cu), {38, 3, 3, 3, CASE_X(REG_PORTRAIT_BARRE_DE_VIE_ENNEMI_X, 3), CASE_Y(REG_PORTRAIT_BARRE_DE_VIE_ENNEMI_Y, 3)}, ECRANS(REG_PORTRAIT_BARRE_DE_VIE_ENNEMI_ECRAN), COMBAT},
	// écrans de combat (pages F0xx de 0x29AE90 : portraits, manches, KO, résultats) : dessinent hors du rectangle de l'enfant,
	// colonnes 7-37, lignes 7-24 [vérifié : cartes NBG0 des dumps COMBAT_DEBUT COMBAT, COMBAT RESULTATS]
	{A(0x002D026Cu), {7, 7, 31, 18, CASE_X(REG_ECRANS_DE_COMBAT_X, 31), CASE_Y(REG_ECRANS_DE_COMBAT_Y, 18)}, ECRANS(REG_ECRANS_DE_COMBAT_ECRAN), PAGE_COMBAT},
	// boutique (pages F080-F082 de 0x29AE90 -> 0x29BB8C) [vérifié : désassemblage, dump SHOPSAT] : 0x29F1E8 dessine dans
	// le bitmap 0x2D028C les objets 4, 3, 2 (stock 0x2FB0DC + n, 0x29FFC8) en x 0, 3, 6 et l'objet vendu (*0x2FB008, si <= 99) en
	// x 9 ; 0x29744E (0x296C84 -> 0x296FCC) pose ces cases dans la carte avec 0x297F38 : bitmap col. 0-8 -> carte col. 32-40,
	// bitmap col. 9-11 -> col. 3-5, lignes 15-17. Objet vendu > 99 : cases vides, comme sur Saturn.
	{A(0x002D026Cu), {32, 15, 9, 3, CASE_X(REG_BOUTIQUE_MONNAIES_X, 9), CASE_Y(REG_BOUTIQUE_MONNAIES_Y, 3)}, ECRANS(REG_BOUTIQUE_MONNAIES_ECRAN), PAGE_BOUTIQUE},
	{A(0x002D026Cu), {3, 15, 3, 3, CASE_X(REG_BOUTIQUE_OBJET_VENDU_X, 3), CASE_Y(REG_BOUTIQUE_OBJET_VENDU_Y, 3)}, ECRANS(REG_BOUTIQUE_OBJET_VENDU_ECRAN), PAGE_BOUTIQUE},
	// portrait de dialogue (pages F090-F09F de 0x29AE90 -> 0x29BC4C, commandes de dialogue 1C / 1D) : 12 x 12 cases colonnes 16-27,
	// lignes 5-16, hors du rectangle de l'enfant (10, 9, 24, 15) [vérifié : carte NBG0 du dump PORTRAITFLEURS, page F093]
	{A(0x002D026Cu), {16, 5, 12, 12, CASE_X(REG_PORTRAIT_DE_DIALOGUE_X, 12), CASE_Y(REG_PORTRAIT_DE_DIALOGUE_Y, 12)}, ECRANS(REG_PORTRAIT_DE_DIALOGUE_ECRAN), PAGE_PORTRAIT},
	// logo PAUSE (enfant 0x2D03E8, rappel 0x295E0C ; montré par 0x296080 quand 0x2FB029 ≠ 0, Start = bit 4 posé par 0x0600D724) :
	// 6 x 2 cases colonnes 19-24, lignes 14-15 (0x29601E : 0x2A4BE0 et lignes 14, 15 refaites) [vérifié : désassemblage]. Sans zone
	// avant : visible seulement sous le rectangle d'un titrage (lignes 12-15).
	{A(0x002D03E8u), {19, 14, 6, 2, REG_PAUSE_BRANCHE ? CASE_X(REG_PAUSE_X, 6) : -1, REG_PAUSE_BRANCHE ? CASE_Y(REG_PAUSE_Y, 2) : -1}, ECRANS(REG_PAUSE_ECRAN), TOUJOURS},
	// flèches de caméra (même enfant, 0x295E0C ; palette animée par 0x296080 -> 0x29E35C / 0x29E420) [vérifié : désassemblage,
	// dump CAMERALR] : L tenu (0x2FB029 bit 0) = 4 flèches haut, bas (4 x 2 cases col. 20-23, lig. 2-3 / 26-27), gauche, droite
	// (2 x 4 cases col. 2-3 / 40-41, lig. 13-16) ; R tenu (bit 1) = 4 flèches en coin (2 x 2 cases col. 2-3 / 40-41, lig. 2-3 / 26-27)
	{A(0x002D03E8u), {20, 2, 4, 2, CASE_X(REG_FLECHE_L_HAUT_X, 4), CASE_Y(REG_FLECHE_L_HAUT_Y, 2)}, ECRANS(REG_FLECHE_L_HAUT_ECRAN), CAMERA_L},
	{A(0x002D03E8u), {20, 26, 4, 2, CASE_X(REG_FLECHE_L_BAS_X, 4), CASE_Y(REG_FLECHE_L_BAS_Y, 2)}, ECRANS(REG_FLECHE_L_BAS_ECRAN), CAMERA_L},
	{A(0x002D03E8u), {2, 13, 2, 4, CASE_X(REG_FLECHE_L_GAUCHE_X, 2), CASE_Y(REG_FLECHE_L_GAUCHE_Y, 4)}, ECRANS(REG_FLECHE_L_GAUCHE_ECRAN), CAMERA_L},
	{A(0x002D03E8u), {40, 13, 2, 4, CASE_X(REG_FLECHE_L_DROITE_X, 2), CASE_Y(REG_FLECHE_L_DROITE_Y, 4)}, ECRANS(REG_FLECHE_L_DROITE_ECRAN), CAMERA_L},
	{A(0x002D03E8u), {2, 2, 2, 2, CASE_X(REG_FLECHE_R_HAUT_GAUCHE_X, 2), CASE_Y(REG_FLECHE_R_HAUT_GAUCHE_Y, 2)}, ECRANS(REG_FLECHE_R_HAUT_GAUCHE_ECRAN), CAMERA_R},
	{A(0x002D03E8u), {40, 2, 2, 2, CASE_X(REG_FLECHE_R_HAUT_DROITE_X, 2), CASE_Y(REG_FLECHE_R_HAUT_DROITE_Y, 2)}, ECRANS(REG_FLECHE_R_HAUT_DROITE_ECRAN), CAMERA_R},
	{A(0x002D03E8u), {2, 26, 2, 2, CASE_X(REG_FLECHE_R_BAS_GAUCHE_X, 2), CASE_Y(REG_FLECHE_R_BAS_GAUCHE_Y, 2)}, ECRANS(REG_FLECHE_R_BAS_GAUCHE_ECRAN), CAMERA_R},
	{A(0x002D03E8u), {40, 26, 2, 2, CASE_X(REG_FLECHE_R_BAS_DROITE_X, 2), CASE_Y(REG_FLECHE_R_BAS_DROITE_Y, 2)}, ECRANS(REG_FLECHE_R_BAS_DROITE_ECRAN), CAMERA_R},
	// timer (0x29614C) : lignes 25-26 (0x29618C), colonnes 34-41 (0x29623C, 0x2962CC) [vérifié : désassemblage, dump BEFORECAPTAIN]
	{A(0x002D040Cu), {34, 25, 8, 2, CASE_X(REG_TIMER_BATEAU_X, 8), CASE_Y(REG_TIMER_BATEAU_Y, 2)}, ECRANS(REG_TIMER_BATEAU_ECRAN), TOUJOURS},
};

// Cases qui bouchent l'encoche des barres (zones `remplace` de ZONES) : noms de motifs NBG0 du cadre de la barre, caractères fixes
// 0x67 intérieur, 0x6E bord gauche, 0x6F bord droit, 0x70 / 0x71 coins bas, 0x72 bas, palette 2 [vérifié : cartes et caractères
// (VRAM 0x60000 + n x 32) identiques dans les dumps AIEBLEU et COMBAT_DEBUT COMBAT ; ces noms bordent la barre de
// l'ennemi (col. 24, lignes 3-4) et de Garian (col. 18)]. Ajout de la DS, demandé par Aru : la Saturn n'a pas de trou.
static const struct { uint8_t x, y, l, h; uint16_t c[4]; } REMPLACE[] = {
	{0, 0, 0, 0, {0}},
	{4, 3, 2, 2, {0x206E, 0x2067, 0x2070, 0x2072}},   // 1 : Garian en jeu, col. 4-5
	{5, 3, 1, 2, {0x206E, 0x2070}},                   // 2 : Garian en combat, col. 5
	{38, 3, 1, 2, {0x206F, 0x2071}},                  // 3 : ennemi, col. 38
};
void fenetres_remplacer(int remplace, uint32_t sx, uint32_t sy, uint16_t *brut) {
	if (remplace <= 0 || remplace >= (int)(sizeof(REMPLACE) / sizeof(REMPLACE[0])))
		return;
	uint32_t x = sx - REMPLACE[remplace].x, y = sy - REMPLACE[remplace].y;
	if (x < REMPLACE[remplace].l && y < REMPLACE[remplace].h)
		*brut = REMPLACE[remplace].c[y * REMPLACE[remplace].l + x];
}

// Pendant le combat (0x060FDD44 = 5, boucle 0x0600E22C) seules ces zones peuvent être montrées : barres de vie du combat, écrans
// de combat, PAUSE et timer (toujours) [vérifié : dumps 1, 1AVANT, 1bis, COMBAT_DEBUT COMBAT, COMBAT RESULTATS, BILAN ATTAQUE
// SPECIAL, CAPTURE CHANCE : 0x060FDD44 = 5, NBG0 = HUD lignes 2-5, écran de combat lignes 7-24, PAUSE ; mesure_combat_bas.py].
// Aucune en haut : vdp2_rendu.c ne garde aucune case du NBG0 dans la fenêtre A pendant tout le combat.
bool fenetres_combat_en_haut(void) {
	for (unsigned i = 0; i < sizeof(ZONES) / sizeof(ZONES[0]); i++)
		if ((ZONES[i].ecrans & M_HAUT) && (ZONES[i].mode == COMBAT || ZONES[i].mode == PAGE_COMBAT || ZONES[i].mode == TOUJOURS))
			return true;
	return false;
}

static bool zone_active(unsigned i, uint32_t c) {
	if (ZONES[i].mode == TOUJOURS)
		return true;
	if (ZONES[i].mode == CAMERA_L || ZONES[i].mode == CAMERA_R)   // flèches de caméra : 0x2FB029 bit 0 = L, bit 1 = R
		return (rd8(0x002FB029u) & (ZONES[i].mode == CAMERA_L ? 1 : 2)) != 0;
	uint32_t page = rd32(A(0x002D03A8u));   // page en cours (posée par 0x29DAE0)
	if (ZONES[i].mode == PAGE_BOUTIQUE)   // F080-F08F : boutique (0x29BB8C)
		return (page & 0xFFF0) == 0xF080;
	if (ZONES[i].mode == PAGE_PORTRAIT)   // F090-F09F : portrait de dialogue (0x29BC4C)
		return (page & 0xFFF0) == 0xF090;
	if (ZONES[i].mode == PAGE_COMBAT)   // autres F0xx : écrans de combat
		return (page & 0xF000) == 0xF000 && (page & 0xFFF0) != 0xF080 && (page & 0xFFF0) != 0xF090;
	return (ZONES[i].mode == COMBAT) == (rd32(c + 0x2C) == 0);
}

// Écran des slots de sauvegarde (pages A6xx de 0x29839C : oiseau noir, commande de script 0x14 -> 0x299C58) [vérifié : désassemblage,
// dump OISEAU SLOTS SAVES]. Sur Saturn c'est l'enfant 0x2D026C montré dans la carte NBG0 avec son rectangle (10, 9, 24, 15 : posé par
// le jeu), le message (« Choose memory slot ») étant la fenêtre de texte 0x2D01B0. La DS le montre donc comme les autres fenêtres
// (zone = rectangle du jeu, place de « Menu des sauvegardes » dans reglages/titrages.xml), pas par le carnet.
bool fenetres_page_sauvegarde(void) {
	return (rd32(A(0x002D03A8u)) & 0xFF00u) == 0xA600u && (rd8(A(0x002D026Cu) + 0x18) & 0x40);
}

// Portrait de dialogue (pages F090-F09F de 0x29AE90 -> 0x29BC4C, commandes de dialogue 1C / 1D) [vérifié : table des pages,
// dump PORTRAITFLEURS page F093] : montré par sa zone (ZONES), jamais par le carnet (affichage_ds.md §3-4 : sinon une image en
// haut puis en bas).
bool fenetres_page_portrait(void) {
	return (rd32(A(0x002D03A8u)) & 0xFFF0u) == 0xF090u;
}

// Titrage affiché (n° d'image de 0x295B80) et réglages branchés de reglages/titrages.xml.
static uint32_t titrage_n = 255;
static const struct { uint8_t n; int16_t x, y; uint8_t ecran; } TITRAGES[] = {REG_TITRAGES_OUI};

// Logo PAUSE montré : 0x29601E le dessine dans la carte NBG0, colonnes 19-24, lignes 14-15, par-dessus ce qui y est [vérifié :
// désassemblage]. La DS le montre par sa zone (ZONES), à sa place réglée ; toute autre zone ou rectangle qui couvre ces cases
// (écran de combat 0x2D026C colonnes 7-37 lignes 7-24 : READY ; titrage 0x2D03B4) le recopierait une 2e fois [vérifié : captures
// d'Aru] : ces cases sont retirées des autres zones.
// branche="non" (XML) : logo à sa place Saturn, rien n'est retiré (les zones qui couvrent ces cases le montrent au même endroit,
// sans trou) ; branche="oui" : logo déplacé au pivot du XML et cases retirées des autres zones (trou dans READY / FIGHT 1, car le
// logo a remplacé ces cases dans la carte NBG0) [choix d'Aru : « non » en attendant d'y revenir].
static bool pause_montree(void) {
	for (uint32_t c = rd32(LISTE + 4); c; c = rd32(c + 0x1C))
		if (c == A(0x002D03E8u))
			return (rd8(c + 0x18) & 0x40) != 0;
	return false;
}

// Ajoute le rectangle `q` en retirant les cases du rectangle `p` (jusqu'à 4 morceaux autour ; p.l = 0 : rien à retirer). Un morceau
// garde sa place relative : si q est déplacé (dx >= 0), le morceau l'est du même décalage.
static void ajouter_sans(Fenetre_rect *r, int *n, int max, Fenetre_rect q, Fenetre_rect p) {
	int x0 = q.x, y0 = q.y, x1 = q.x + q.l, y1 = q.y + q.h;
	int px0 = p.x, py0 = p.y, px1 = p.x + p.l, py1 = p.y + p.h;
	if (p.l <= 0 || p.h <= 0 || px1 <= x0 || px0 >= x1 || py1 <= y0 || py0 >= y1) {   // pas de recouvrement
		if (*n < max)
			r[(*n)++] = q;
		return;
	}
	if (px0 < x0) px0 = x0;
	if (py0 < y0) py0 = y0;
	if (px1 > x1) px1 = x1;
	if (py1 > y1) py1 = y1;
	const int morceaux[4][4] = {{x0, y0, x1, py0}, {x0, py1, x1, y1}, {x0, py0, px0, py1}, {px1, py0, x1, py1}};   // haut, bas, gauche, droite
	for (int k = 0; k < 4; k++) {
		int a = morceaux[k][0], b = morceaux[k][1], c = morceaux[k][2], d = morceaux[k][3];
		if (c <= a || d <= b || *n >= max)
			continue;
		Fenetre_rect m = {a, b, c - a, d - b, q.dx < 0 ? -1 : q.dx + (a - x0), q.dy < 0 ? -1 : q.dy + (b - y0), q.remplace};
		r[(*n)++] = m;
	}
}

// Ajoute `q` en retirant les cases de la zone PAUSE si le logo est montré.
static void ajouter_sans_pause(Fenetre_rect *r, int *n, int max, Fenetre_rect q) {
	Fenetre_rect p = {0};
	if (REG_PAUSE_BRANCHE && pause_montree())
		for (unsigned i = 0; i < sizeof(ZONES) / sizeof(ZONES[0]); i++)
			if (ZONES[i].enfant == A(0x002D03E8u))
				p = ZONES[i].z;
	ajouter_sans(r, n, max, q, p);
}

static void ajouter(Fenetre_rect *r, int *n, int max, Fenetre_rect q, uint32_t enfant) {
	if (enfant == A(0x002D03E8u)) {
		if (*n < max)
			r[(*n)++] = q;
	} else
		ajouter_sans_pause(r, n, max, q);
}

static int zones(Ecran e, Fenetre_rect *r, int max) {
	int n = 0;
	for (uint32_t c = rd32(LISTE + 4); c && n < max; c = rd32(c + 0x1C)) {
		if (!(rd8(c + 0x18) & 0x40) || ecran_de(c) != ECRAN_HAUT)   // pas montré, ou pas dessiné dans la carte
			continue;
		bool a_zone = false;   // une zone active : l'enfant est montré par ses zones ; sinon, cas suivants (rectangle)
		for (unsigned i = 0; i < sizeof(ZONES) / sizeof(ZONES[0]); i++)
			if (ZONES[i].enfant == c && zone_active(i, c)) {
				a_zone = true;
				if (ZONES[i].ecrans & (e == ECRAN_HAUT ? M_HAUT : M_BAS)) {
					Fenetre_rect t[4];   // z moins `sans` : 4 morceaux au plus
					int m = 0;
					ajouter_sans(t, &m, 4, ZONES[i].z, ZONES[i].sans);
					for (int k = 0; k < m; k++)
						ajouter(r, &n, max, t[k], c);
				}
			}
		if (a_zone)
			continue;
		if (c == A(0x002D026Cu) && fenetres_page_sauvegarde() && REG_MENU_DES_SAUVEGARDES_BRANCHE) {   // slots : place du XML
			int l = (int32_t)rd32(c + 8), h = (int32_t)rd32(c + 0xC);
			if ((REG_MENU_DES_SAUVEGARDES_ECRAN ? ECRAN_HAUT : ECRAN_BAS) == e && l > 0 && h > 0) {
				Fenetre_rect q = {(int32_t)rd32(c), (int32_t)rd32(c + 4), l, h,
				                  CASE_X(REG_MENU_DES_SAUVEGARDES_X, l), CASE_Y(REG_MENU_DES_SAUVEGARDES_Y, h)};
				// Le rectangle du jeu (lignes 9-23) recouvre le haut de la fenêtre de texte (0x2D01B0, lignes 22-) [vérifié : dump
				// OISEAU SLOTS SAVES] : confondus sur Saturn, mais déplacé ici il recopierait le message une 2e fois (dialogue.c le
				// montre déjà) [vérifié : capture DS]. Ses cases sont retirées tant que la fenêtre est montrée.
				Fenetre_rect t = {0};
				if (rd8(A(0x002D01B0u) + 0x18) & 0x40)
					t = (Fenetre_rect){(int32_t)rd32(A(0x002D01B0u)), (int32_t)rd32(A(0x002D01B0u) + 4), (int32_t)rd32(A(0x002D01B0u) + 8),
					                   (int32_t)rd32(A(0x002D01B0u) + 0xC), 0, 0};
				ajouter_sans(r, &n, max, q, t);
			}
			continue;
		}
		if (c == A(0x002D03B4u) && (int32_t)rd32(c + 8) > 0 && (int32_t)rd32(c + 0xC) > 0) {   // titrage : place du XML si branché
			int l = (int32_t)rd32(c + 8), h = (int32_t)rd32(c + 0xC), k = 0;
			while (TITRAGES[k].n != 255 && TITRAGES[k].n != titrage_n)
				k++;
			Ecran cible = TITRAGES[k].n == 255 ? ECRAN_HAUT : TITRAGES[k].ecran ? ECRAN_HAUT : ECRAN_BAS;
			// Légende des fresques : même enfant, dessiné par 0x295BE4 depuis l'automate 0x295930 (*0x2D0028 = état 1-4, 0 hors
			// légende) [vérifié : désassemblage dump LONG AGO]. Images de 32 x 4 à 12 cases, jusqu'à 337 cases non vides
			// (PROGRAM.514 n° 13) : plus que les 256 du NBG0 du haut (lettres coupées, captures d'Aru) ; 601 en bas (B_CASES).
			bool legende = REG_LEGENDE_BRANCHE && rd32(0x002D0028u) != 0;
			if (legende)
				cible = REG_LEGENDE_ECRAN ? ECRAN_HAUT : ECRAN_BAS;
			if (cible != e)
				continue;
			Fenetre_rect q = {(int32_t)rd32(c), (int32_t)rd32(c + 4), l, h, -1, -1};
			if (legende) {
				q.dx = CASE_X(REG_LEGENDE_X, l);
				q.dy = CASE_Y(REG_LEGENDE_Y, h);
			} else if (TITRAGES[k].n != 255) {
				q.dx = CASE_X(TITRAGES[k].x, l);
				q.dy = CASE_Y(TITRAGES[k].y, h);
			}
			ajouter(r, &n, max, q, c);
		} else if (e == ECRAN_HAUT && (int32_t)rd32(c + 8) > 0 && (int32_t)rd32(c + 0xC) > 0) {
			Fenetre_rect q = {(int32_t)rd32(c), (int32_t)rd32(c + 4), (int32_t)rd32(c + 8), (int32_t)rd32(c + 0xC), -1, -1};
			ajouter(r, &n, max, q, c);
		}
	}
	return n;
}

// Dans l'ordre de la liste (celui de la composition 0x2A6594 : un enfant suivant recouvre le précédent).
int fenetres_haut(Fenetre_rect *r, int max) {
	return zones(ECRAN_HAUT, r, max);
}
int fenetres_bas(Fenetre_rect *r, int max) {
	return zones(ECRAN_BAS, r, max);
}

// Fondu n° 0 [vérifié : désassemblage] : 0x293EAC le pose (0x2D0468..0x2D046E) et met le bit 0x10 de 0x2D0001 ; à chaque image
// 0x293F14 fait varier le ratio du NBG0 (CCRNA, 0x29E318) et efface le bit à l'image où il atteint la cible. Seul utilisateur :
// l'automate des titrages 0x295C78 (*0x2D0024 : 1 apparition 31 -> 0, 2 montré, 3 attente puis disparition 0 -> 31, 4 attend la
// fin du fondu puis cache l'enfant 0x2D03B4, 5, 6 : 0x293FDC remet CCRNA à *0x2FB006, état 0). 0x293B34 appelle 0x295C78 avant
// 0x293F14 : à l'image où la disparition finit (CCRNA 31, bit effacé), l'état 4 n'a pas encore vu le bit et le titrage est encore
// montré ; il est caché à l'image suivante. Le ratio 31 du jeu vaut jusqu'à 0x293FDC : tenu pendant les états 4 à 6 (sinon le
// titrage revenait opaque une image : flash à la fin du fondu). Le fondu n° 1 (bit 0x08) agit sur le décalage de couleur.
bool fenetres_fondu(void) {
	uint32_t etat = rd32(ETAT + 0x24);
	return (rd8(ETAT + 1) & 0x10) != 0 || (etat >= 4 && etat <= 6);
}

bool fenetres_service(uint32_t a) {
	switch (a) {
	case A(0x00295B80):   // vecteur *0x29204C (routines natives de PROGRAM.003) : titrage n° r4, image de la table *0x2B902C
		titrage_n = R[4];   // retenu pour la place du XML (zones)
		/* fall through */
	// Barre de vie (enfant 0x2D017C) [vérifié : désassemblage ; rôles d'après les adresses lues, à confirmer] : appels vides avant.
	case A(0x00295758):   // vecteur *0x292058 (0x0601BE1A) : montre la barre de vie (crée l'enfant 0x2D017C)
	case A(0x002957BC):   // vecteur *0x29205C (0x0600E6DE...) : lignes de la barre de vie à redessiner (0x2A66FA)
	case A(0x0029567C):   // vecteur *0x292060 (jeu, PROGRAM.003) : valeurs de la barre (PV 0x060DEFB4...)
	case A(0x002957E4):   // vecteur *0x292084 (0x0601BE3E) : cache la barre de vie
	// Ouvreur de pages *0x292078 (gestionnaire 0x29839C, enfant 0x2D026C) hors carnet : écrans de combat F0xx (boucle 0x0600E22C,
	// script natif 0x27AEDE). Met 0x2FB028 = 1 (combat en pause pendant l'écran). Appel vide auparavant. docs/combats.md
	case A(0x0029DAE0):
	// Fermeture de l'écran système (enfant 0x2D026C : +0x18 bit 0x40 = 0, bit 0x80 ; 0x2D015C bit 0x80). Appelée hors carnet par
	// l'automate des messages 0x2A5438 à la fin d'un message si le drapeau 322 (0x060FDC94 bit 2, 0x2A6200) est posé : c'est ainsi
	// que la boutique (F082) se ferme quand on quitte le marchand [vérifié : désassemblage 0x2A54E8-0x2A54FA ; dump SHOPSAT :
	// drapeau 322 posé, page F082]. Appel vide auparavant : icônes de la boutique restées sur l'écran du bas.
	case A(0x0029DB6C):
		CALL_SYSTEME(a);
		return true;
	case A(0x00293B34):   // vecteur *0x29200C, à chaque image (0x0600CC06) : gestionnaire de fenêtres, exécuté tel quel
		// (fenêtre de texte comprise : manette, attente de touche, Oui/Non, machine à écrire ; docs/dialogues.md)
		// Page F000 (portraits) : 0x29EFD8 prend l'image de l'ennemi dans son fichier (*0x060B0000, PROGRAM.128 pour Bilan, lu en
		// asynchrone par le script, 0x0601B18A) et dessine Garian à la place si elle est encore à 0. Sur DS la lecture par
		// tranches n'avait pas atteint l'image (fin du fichier) : Garian en double [vérifié : capture DS ; Saturn plus
		// rapide supposé]. La lecture en cours est terminée avant le dessin.
		if (rd32(A(0x002D03A8u)) == 0xF000u)
			saturn_lecture_finir();
		CALL_SYSTEME(a);
		return true;
	case A(0x002942B8):   // vecteur *0x292010, à chaque image (0x0600CC16) : transferts, composition du NBG0, exécutés tels quels ;
		// la composition ne dessine que les enfants de l'écran du haut (fenetres_masquer_bas)
		aiguiller_composition = true;
		CALL_SYSTEME(a);
		aiguiller_composition = false;
		return true;
	}
	return false;
}

