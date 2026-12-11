// Chargement des modules de code traduits (modules.h). Deux zones : le tampon de salle (titre, PROGRAM.506) et zone_salle (fonds).
#include <nds.h>
#include <stdio.h>
#include "modules.h"
#include "modules_liste.h"
#include "salle.h"

extern uint32_t saturn_module_n, saturn_module_base, saturn_module_taille;   // saturn_rt.c : module Saturn chargé (0 = aucun)
bool salle_tampon_perdu;
uint8_t module_zone_salle[MODULE_ZONE_SALLE_TAILLE] __attribute__((aligned(32)));

static const struct { uint32_t n; int zone; } liste[] = { MODULES_LISTE };

char *chemin_numero(char *d, uint32_t taille, const char *debut, uint32_t n, const char *fin) {
	char chiffres[10];
	int k = 0;
	do {
		chiffres[k++] = (char)('0' + n % 10);
		n /= 10;
	} while (n || k < 3);
	uint32_t i = 0;
	for (; *debut && i + 1 < taille; debut++)
		d[i++] = *debut;
	while (k && i + 1 < taille)
		d[i++] = chiffres[--k];
	for (; *fin && i + 1 < taille; fin++)
		d[i++] = *fin;
	if (taille)
		d[i] = 0;
	return d;
}
static uint32_t charge[2];   // module présent dans chaque zone

bool module_traduit(uint32_t n) {
	for (unsigned i = 0; i < sizeof(liste) / sizeof(liste[0]); i++)
		if (liste[i].n == n)
			return true;
	return false;
}

static int zone_de(uint32_t n) {
	for (unsigned i = 0; i < sizeof(liste) / sizeof(liste[0]); i++)
		if (liste[i].n == n)
			return liste[i].zone;
	return -1;
}

static uint8_t *zone_adresse(int zone, uint32_t *taille) {
	if (zone == MODULE_ZONE_TITRE) {
		*taille = SALLE_TAMPON_TAILLE;
		return salle_tampon;
	}
	*taille = MODULE_ZONE_SALLE_TAILLE;
	return module_zone_salle;
}

bool module_charger(uint32_t n) {
	int zone = zone_de(n);
	if (zone < 0)
		return false;
	if (charge[zone] == n)
		return true;
	uint32_t max;
	uint8_t *d = zone_adresse(zone, &max);
	char chemin[32];
	chemin_numero(chemin, sizeof(chemin), "nitro:/modules/m", n, ".bin");
	charge[zone] = 0;
	FILE *f = fopen(chemin, "rb");
	if (!f) {
		iprintf("\x1b[4;0HModule %lu absent ", (unsigned long)n);
		return false;
	}
	uint32_t lu = fread(d, 1, max + 1, f);   // max + 1 : détecte un module trop grand pour sa zone
	fclose(f);
	if (lu == 0 || lu > max) {
		iprintf("\x1b[4;0HModule %lu trop grand ", (unsigned long)n);   // erreur : zone trop petite (modules.ld)
		return false;
	}
	if (zone == MODULE_ZONE_TITRE)
		salle_tampon_perdu = true;
	DC_FlushRange(d, lu);
	IC_InvalidateAll();
	charge[zone] = n;
	return true;
}


bool module_appeler(uint32_t a) {
	int zone = zone_de(saturn_module_n);
	if (zone < 0 || charge[zone] != saturn_module_n)
		return false;
	uint32_t max;
	const struct module_entree *e = (const struct module_entree *)zone_adresse(zone, &max);
	for (; e->a; e++)
		if (e->a == a) {
			e->f();
			return true;
		}
	return false;
}


// Le tampon de salle va être réécrit par une salle : le titre qu'il contenait n'existe plus (appels vers 0x0603xxxx : service vide).
void module_titre_perdu(void) {
	if (!charge[MODULE_ZONE_TITRE])
		return;
	if (saturn_module_n == charge[MODULE_ZONE_TITRE])
		saturn_module_n = saturn_module_base = saturn_module_taille = 0;
	charge[MODULE_ZONE_TITRE] = 0;
}
