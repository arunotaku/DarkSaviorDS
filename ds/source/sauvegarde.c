// Sauvegardes DS.
// La sauvegarde est celle du jeu Saturn (docs/sauvegarde.md) : un fichier « DARKSAVE_nn » de 0x7C0 octets, image de la RAM
// 0x2E1004 (en-tête 0x100 : somme, signature, slots occupés +0x24..+0x26, dernier slot +0x27 ; puis 3 slots de 0x240 octets
// remplis depuis la table 0x2B80A4). Le jeu l'écrit lui-même (oiseau noir : écran 0xA600, 0x2A0ADC) par la bibliothèque BUP du
// BIOS Saturn. La DS ne remplace que cette bibliothèque : la mémoire de sauvegarde interne est gardée dans <rom>.sav sur la SD.
// Fichier : <rom>.sav à côté de la ROM (argv[0]), sinon fat:/DarkSaviorDS.sav. Sans carte SD : la mémoire existe mais rien n'est gardé.

#include <nds.h>
#include <fat.h>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "sauvegarde.h"
#include "saturn_rt.h"
#include "triches.h"

#define NB_SLOTS 3
#define VERSION 2

// --- Bibliothèque BUP (BIOS Saturn) ---
// *0x06000358 = BUP_Init (BIOS 0x0007D600) ; BUP_Init écrit en *0x06000354 l'adresse de la table des fonctions (+4 SelPart,
// +8 Format, +0xC Stat, +0x10 Write, +0x14 Read, +0x18 Delete, +0x1C Dir, +0x20 Verify, +0x24 GetDate, +0x28 SetDate).
// Sur DS, les fonctions sont des adresses du BIOS (jamais traduites) que saturn_service passe à sauvegarde_service.
#define BUP_INIT 0x0007D600u
#define BUP_TABLE 0x0007D700u   // + décalage de la fonction dans la table
#define BUP_NON 1               // codes d'erreur de la bibliothèque
#define BUP_NOT_ENOUGH_MEMORY 4
#define BUP_NOT_FOUND 5
#define BUP_FOUND 6
#define BUP_NO_MATCH 7

#define NB_FICHIERS 4           // le jeu n'en crée qu'un
#define TAILLE_MAX 0x800
#define TAILLE_DIR 36           // BupDir : nom[12], commentaire[11], langue, date +0x18, taille +0x1C, blocs +0x20
#define BLOC 64                 // mémoire interne : 32 Ko en blocs de 64 octets
#define NB_BLOCS 512

typedef struct {
	u8 dir[TAILLE_DIR];         // dir[0] == 0 : libre
	u8 donnees[TAILLE_MAX];
} Fichier;

static struct {
	char magie[4];              // "DSBU"
	u32 version;
	Fichier f[NB_FICHIERS];
} memoire;

static char chemin[256] = "fat:/DarkSaviorDS.sav";
static bool sd;

// Écrit toute la mémoire de sauvegarde dans le fichier (l'ancien affichage SAVE OK / SAVE ERR : docs/debug.md).
static void ecrire_fichier(void) {
	if (!sd)
		return;
	FILE *f = fopen(chemin, "wb");
	if (f) {
		fwrite(&memoire, 1, sizeof(memoire), f);
		fclose(f);
	}
}

static void memoire_videe(void) {
	memset(&memoire, 0, sizeof(memoire));
	memcpy(memoire.magie, "DSBU", 4);
	memoire.version = VERSION;
}

void sauvegarde_init(int argc, char **argv) {
	memoire_videe();
	DIR *d = opendir("fat:/");   // nitroFSInit monte déjà la SD quand la ROM est lancée depuis la carte
	if (!d && fatInitDefault())
		d = opendir("fat:/");
	sd = d != NULL;
	if (d)
		closedir(d);
	if (!sd)
		return;
	if (argc > 0 && argv[0] && (!strncmp(argv[0], "fat:", 4) || !strncmp(argv[0], "sd:", 3))) {
		strncpy(chemin, argv[0], sizeof(chemin) - 5);
		chemin[sizeof(chemin) - 5] = 0;
		char *point = strrchr(chemin, '.');
		if (point && !strchr(point, '/'))
			strcpy(point, ".sav");
		else
			strcat(chemin, ".sav");
	}
	FILE *f = fopen(chemin, "rb");
	if (!f)
		return;
	// ancien format « DSDS » (réglages seuls) ou fichier abîmé : mémoire vide
	if (fread(&memoire, 1, sizeof(memoire), f) != sizeof(memoire) || memcmp(memoire.magie, "DSBU", 4) || memoire.version != VERSION)
		memoire_videe();
	fclose(f);
}

static u32 taille(const Fichier *f) {
	return f->dir[0x1C] << 24 | f->dir[0x1D] << 16 | f->dir[0x1E] << 8 | f->dir[0x1F];
}

static int blocs(const Fichier *f) {
	return (taille(f) + BLOC - 1) / BLOC + 1;   // + bloc d'en-tête [supposé]
}

static void lire_nom(u32 a, char nom[12]) {
	for (int i = 0; i < 12; i++)
		nom[i] = i < 11 ? rd8(a + i) : 0;
}

static Fichier *chercher(u32 nom_saturn) {
	char nom[12];
	lire_nom(nom_saturn, nom);
	for (int i = 0; i < NB_FICHIERS; i++)
		if (memoire.f[i].dir[0] && !strncmp((char *)memoire.f[i].dir, nom, 11))
			return &memoire.f[i];
	return NULL;
}

static int blocs_libres(void) {
	int n = NB_BLOCS;
	for (int i = 0; i < NB_FICHIERS; i++)
		if (memoire.f[i].dir[0])
			n -= blocs(&memoire.f[i]);
	return n;
}

bool sauvegarde_service(u32 a) {
	if (a == BUP_INIT) {   // BUP_Init(r4 bibliothèque, r5 travail, r6 BupConfig[3]) : seule la mémoire interne existe
		wr32(0x06000354u, R[5]);
		for (u32 k = 4; k <= 0x28; k += 4)
			wr32(R[5] + k, BUP_TABLE + k);
		wr16(R[6], 1);       // unité 1 (interne), 1 partition
		wr16(R[6] + 2, 1);
		for (u32 k = 4; k < 12; k += 2)
			wr16(R[6] + k, 0);   // pas de cartouche
		return true;
	}
	if (a - BUP_TABLE > 0x28 || (a & 3))
		return false;
	if (R[4] != 0 && a != BUP_TABLE + 0x24 && a != BUP_TABLE + 0x28) {   // unité absente
		R[0] = BUP_NON;
		return true;
	}
	switch (a - BUP_TABLE) {
	case 0x04:   // SelPart(unité, partition)
		R[0] = 0;
		return true;
	case 0x08:   // Format(unité)
		memoire_videe();
		ecrire_fichier();
		R[0] = 0;
		return true;
	case 0x0C: { // Stat(unité, taille r5, BupStat* r6) : totalsize, totalblock, blocksize, freesize, freeblock, datanum
		int libres = blocs_libres(), entrees = 0;
		for (int i = 0; i < NB_FICHIERS; i++)
			entrees += !memoire.f[i].dir[0];
		int besoin = (R[5] + BLOC - 1) / BLOC + 1;
		int n = R[5] > TAILLE_MAX ? 0 : libres / besoin;
		wr32(R[6], NB_BLOCS * BLOC);
		wr32(R[6] + 4, NB_BLOCS);
		wr32(R[6] + 8, BLOC);
		wr32(R[6] + 12, libres * BLOC);
		wr32(R[6] + 16, libres);
		wr32(R[6] + 20, n < entrees ? n : entrees);
		R[0] = 0;
		return true;
	}
	case 0x10: { // Write(unité, BupDir* r5, données r6, r7 : 1 = ne pas écraser)
		Fichier *f = chercher(R[5]);
		if (f && R[7]) {
			R[0] = BUP_FOUND;
			return true;
		}
		for (int i = 0; !f && i < NB_FICHIERS; i++)
			if (!memoire.f[i].dir[0])
				f = &memoire.f[i];
		u32 n = rd32(R[5] + 0x1C);
		if (!f || n > TAILLE_MAX) {
			R[0] = BUP_NOT_ENOUGH_MEMORY;
			return true;
		}
		for (int i = 0; i < TAILLE_DIR; i++)
			f->dir[i] = rd8(R[5] + i);
		f->dir[11] = 0;
		for (u32 i = 0; i < n; i++)
			f->donnees[i] = rd8(R[6] + i);
		int b = blocs(f);
		f->dir[0x20] = b >> 8;
		f->dir[0x21] = b;
		ecrire_fichier();
		R[0] = 0;
		return true;
	}
	case 0x14:   // Read(unité, nom r5, données r6)
	case 0x20: { // Verify(unité, nom r5, données r6)
		Fichier *f = chercher(R[5]);
		if (!f) {
			R[0] = BUP_NOT_FOUND;
			return true;
		}
		R[0] = 0;
		for (u32 i = 0, n = taille(f); i < n; i++) {
			if (a == BUP_TABLE + 0x14)
				wr8(R[6] + i, f->donnees[i]);
			else if (rd8(R[6] + i) != f->donnees[i])
				R[0] = BUP_NO_MATCH;
		}
		return true;
	}
	case 0x18: { // Delete(unité, nom r5)
		Fichier *f = chercher(R[5]);
		if (!f) {
			R[0] = BUP_NOT_FOUND;
			return true;
		}
		memset(f, 0, sizeof(*f));
		ecrire_fichier();
		R[0] = 0;
		return true;
	}
	case 0x1C: { // Dir(unité, début du nom r5, taille du tableau r6, BupDir* r7) : nombre de fichiers dont le nom commence ainsi
		char nom[12];
		lire_nom(R[5], nom);
		int l = strlen(nom), n = 0;
		for (int i = 0; i < NB_FICHIERS; i++) {
			if (!memoire.f[i].dir[0] || strncmp((char *)memoire.f[i].dir, nom, l))
				continue;
			if (n < (int)(R[6] & 0xFFFF))
				for (int k = 0; k < TAILLE_DIR; k++)
					wr8(R[7] + n * TAILLE_DIR + k, memoire.f[i].dir[k]);
			n++;
		}
		R[0] = n > (int)(R[6] & 0xFFFF) ? (u32)-n : (u32)n;
		return true;
	}
	case 0x24:   // GetDate(date r4, BupDate* r5) : pas d'horloge lue [à faire]
		for (int k = 0; k < 6; k++)
			wr8(R[5] + k, 0);
		return true;
	case 0x28:   // SetDate(BupDate* r4) : date en minutes [à faire]
		R[0] = 0;
		return true;
	}
	return false;
}

// Ancien menu de slots ASCII (console de l'écran du bas, sans PROGRAM.506) retiré : code dans le commit 5818856
// (docs/debug.md). Le menu des sauvegardes est celui du titre traduit (titre.c, titre_ecran.c).

void sauvegarde_bios(void) {
	wr32(0x06000358u, BUP_INIT);   // vecteur posé par le BIOS Saturn au démarrage
}

// --- Sauvegarde instantanée (option de decompilation/outils/cheats.xml) ---
// R ouvre le même écran que l'oiseau noir, là où X ouvrirait le carnet. [vérifié : désassemblage PROGRAM.002 / 004 US]
// - Porte : 0x0600F484 (manette de Garian, appelée seulement par la boucle de terrain 0x0600CBC4 ; combat : 0x0600E1C8) ignore la
//   manette si le verrou 0x060FE688 vaut -1 (cinématique) ; X (0x40) ouvre le carnet (0x0600F42C) si 0x060FDCF2 == 0. L'accroche
//   est au même endroit (0x0600F510). En plus : verrou à 0 (autre valeur = manette jouée par un script, 0x06028994) et pas de
//   message ouvert (0x2FB03D, docs/dialogues.md).
// - Ouverture : 0x0600F42C (0x0600D2A6, 0x0600D2A0 deux fois, fin de liste VDP1, cadence 1, système, cadence 2) avec, à la place
//   du carnet (*0x292014 = 0x2A0E50 : 0x29DAE0(0) + 0x294164), l'écran de la commande 0x14 de l'oiseau (0x2A5C86) : bit 7 de
//   0x2D03B0 effacé, 0x29DAE0(0xA600), 0x294164. Le jeu sauve lui-même (0x2A0ADC) : position, salle, drapeaux (table 0x2B80A4).
// - Marque : octet 0x23F du slot (0x2E1104 + slot * 0x240), hors des 0x1D5 octets de la table 0x2B80A4, compris dans la somme et
//   le fichier : 1 = sauvegarde instantanée. Posée ou effacée à chaque sauvegarde (oiseau : 0). Fichier toujours lisible par la Saturn.
// - Lieu : le résumé (0x2A0CB4, +0x18) tire le lieu de la salle sauvée (0x060FDD3E -> 0x2A1106), message 0x94 + n tracé par
//   0x29ED38. Slot marqué : « ? » ajouté par 0x2A2CF0 (une lettre à la suite, comme le « : » de TIME, 0x29EEE4). Codes : espace
//   0x20, « ? » 0x3F (table des caractères de la police du jeu).
#define INSTANT_MARQUE(slot) (0x002E1104u + (slot) * 0x240u + 0x23Fu)
static bool instant_demande, instant_ouvert;

void sauvegarde_instantanee_demander(void) { instant_demande = CHEAT_SAUVEGARDE_INSTANTANEE; }
void sauvegarde_instantanee_oublier(void) { instant_demande = false; }

bool sauvegarde_instantanee_porte(void) {
	bool d = instant_demande;
	instant_demande = false;
	return d && rd32(0x060FE688u) == 0 && !rd8(0x002FB03Du);
}

void sauvegarde_instantanee_ouvrir(void) {
	call_static(A(0x0600D2A6u));
	call_static(A(0x0600D2A0u));
	call_static(A(0x0600D2A0u));
	wr16(0x05C00000u, 0x8000u);
	wr8(0x060FDC53u, 1);
	wr8(A(0x002D03B0u), rd8(A(0x002D03B0u)) & 0x7Fu);
	instant_ouvert = true;
	R[4] = 0xA600u;
	CALL_SYSTEME(A(0x0029DAE0u));
	CALL_SYSTEME(A(0x00294164u));
	instant_ouvert = false;
	wr8(0x060FDC53u, 2);
}

void sauvegarde_instantanee_slot(uint32_t slot) {
	if (slot < NB_SLOTS)
		wr8(INSTANT_MARQUE(slot), instant_ouvert ? 1 : 0);
}

void sauvegarde_instantanee_lieu(uint32_t fenetre, uint32_t slot) {
	if (slot >= NB_SLOTS || rd8(INSTANT_MARQUE(slot)) != 1)
		return;
	R[4] = fenetre; R[5] = 0x20u;
	call_static(A(0x002A2CF0u));
	R[4] = fenetre; R[5] = 0x3Fu;
	call_static(A(0x002A2CF0u));
}
