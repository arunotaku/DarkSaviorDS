// RAM son de la Saturn partagée entre l'ARM9 (PROGRAM.006 traduit, son.c) et l'ARM7 (pilote 68000 traduit, son7.c). docs/son.md
// Octets dans l'ordre de la Saturn (gros-boutiste), comme saturn_hi / saturn_lo. Seules les zones que le pilote et PROGRAM.006 lisent
// sont gardées [vérifié : listing du pilote et dump Ymir PONT_DU_BATEAU scsp-wram.bin] :
//   0x00000-0x07FFF  pilote (PROGRAM.451), ses variables, la boîte aux lettres 0x100-0x1FF, les séquences d'effets 0x5000
//   0x42640-0x43E3F  table des 128 instruments de la banque chargée (0x30 octets chacun ; les échantillons sont à part, ADPCM)
//   0x70000-0x757FF  séquence de la musique (0x70000) et table des morceaux courts PROGRAM.483 (0x74000)
//   0x7B000-0x7BFFF  pile du 68000 (SP de départ 0x0007BFF0)
// Le reste de la RAM son (partie commune PROGRAM.494, échantillons de la banque) n'est lu que par le SCSP : remplacé par les
// échantillons convertis (son_echantillon), rangés comme sur la Saturn [vérifié 0BOOT.BIN 0x06010A7E, 0x2901A8, 88 dumps Ymir] :
//   partie commune (0x8000-0x42640) : chargée une fois au démarrage, jamais réécrite -> nitro:/son/commune.bin, tas de l'ARM9 (son.c)
//   banque (0x42640-0x70000) : réécrite sur place à chaque changement -> nitro:/son/banque_NNN.bin, son_partage.banque
#ifndef SON_PARTAGE_H
#define SON_PARTAGE_H

#include <stdint.h>

#define SON_BAS_TAILLE   0x8000u
#define SON_INSTR_DEBUT  0x42640u
#define SON_INSTR_TAILLE 0x1800u
#define SON_SEQ_DEBUT    0x70000u
#define SON_SEQ_TAILLE   0x5800u
#define SON_PILE_DEBUT   0x7B000u
#define SON_PILE_TAILLE  0x1000u
#define SON_ECH_MAX      128u       // au plus un échantillon par instrument (83 au plus dans les 6 banques)
#define SON_BANQUE_TAILLE 0xEBE0u  // échantillons propres à la banque : plus grosse banque mesurée (487, 60 384 octets)
// Piste audio du CD (narrations de la légende, son.c « CD ») : anneau PCM 16 bits mono joué en boucle par le canal SON_CANAL_CD,
// rempli par l'ARM9 en avance sur la lecture. 12 288 échantillons = 0,56 s à 22 050 Hz.
#define SON_CD_ANNEAU 12288u
#define SON_CD_MINUTERIE 760u      // minuterie DS : 16 756 991 / 760 = 22 048,7 Hz
#define SON_CANAL_CD 15

// Échantillon converti (outils/son/exporter_son.py) : un par (SA, LSA, LEA, format) des instruments de la banque.
typedef struct {
	uint32_t sa;        // SA du SCSP (octets, 20 bits) | PCM8B << 24 | LPCTL << 25
	uint16_t lsa, lea;  // LSA / LEA du SCSP (échantillons depuis SA)
	uint32_t adresse;   // fichier : début des données DS dans la banque ; en mémoire : adresse (son.c la remplit au chargement)
	uint16_t pnt;       // début de boucle (mots de 4 octets, en-tête compris)
	uint16_t len;       // longueur de la boucle (ou du reste si pas de boucle), mots
	uint8_t boucle;     // 1 = boucle (LPCTL 1 ou 3 déroulé), 0 = une fois
	uint8_t diviseur;   // log2 du sous-échantillonnage (0 = fréquence d'origine)
	uint16_t rien;
} son_echantillon;

// Fichiers (outils/son/exporter_son.py) :
//   nitro:/son/commune.bin    « DSC1 » : en-tête, table des échantillons de la partie commune, données ;
//   nitro:/son/banque_NNN.bin « DSB2 » (NNN = PROGRAM) : en-tête, table des instruments (0x1800), table des échantillons propres, données.
typedef struct {
	char magie[4];      // "DSC1" ou "DSB2"
	uint32_t nb_ech;
	uint32_t taille_donnees;
	uint32_t rien;
} son_banque_entete;

typedef struct {
	uint8_t bas[SON_BAS_TAILLE];
	uint8_t instr[SON_INSTR_TAILLE];
	uint8_t seq[SON_SEQ_TAILLE];
	uint8_t pile[SON_PILE_TAILLE];
	// Échantillons écrits par l'ARM9 (son.c) : ech[0..communs) une fois au démarrage (partie commune), ech[communs..) et banque
	// après SON_MSG_ARRET_CANAUX à chaque changement de banque ; nb_ech (communs + propres) en dernier.
	son_echantillon ech[SON_ECH_MAX];
	volatile uint32_t nb_ech;
	volatile uint32_t etat;      // SON_ETAT_* (ARM7)
	uint32_t rien[2];
	uint8_t banque[SON_BANQUE_TAILLE] __attribute__((aligned(32)));   // 0x42640 : échantillons propres de la banque chargée
	int16_t cd[SON_CD_ANNEAU] __attribute__((aligned(32)));            // anneau de la piste CD (écrit par l'ARM9)
} son_partage;

// Messages ARM9 -> ARM7 (canal PXI User0, valeur immédiate)
#define SON_MSG_COMMANDE 0   // un bloc de commande vient d'être écrit (0x100-0x13F)
#define SON_MSG_ARRET    1   // SMPC SNDOFF (commande 7) : pilote arrêté, canaux coupés
#define SON_MSG_RESET    2   // SMPC SNDON (commande 6) : pilote relancé depuis le reset (0x242)
#define SON_MSG_ARRET_CANAUX 4   // couper les canaux avant de remplacer les échantillons (réponse quand c'est fait)
#define SON_MSG_ADRESSE  3   // réponse : adresse de son_partage - 0x02000000 (une fois, au démarrage)
#define SON_MSG_CD_JOUER 5   // anneau cd rempli : canal SON_CANAL_CD retiré au pilote et joué en boucle (réponse au départ)
#define SON_MSG_CD_ARRET 6   // canal SON_CANAL_CD arrêté et rendu au pilote (réponse quand c'est fait)

#define SON_ETAT_ARRETE  0
#define SON_ETAT_MARCHE  1

#endif
