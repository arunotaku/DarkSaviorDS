// Modules de code traduits chargés à la demande depuis la ROM (nitro:/modules/m<n>.bin), compilés et liés à part (ds/modules.sh) à
// l'adresse de leur zone fixe : comme la Saturn, qui charge le code des salles en 0x260000. docs/modules_a_la_demande.md
#ifndef MODULES_H
#define MODULES_H

#include <stdint.h>
#include <stdbool.h>

// Table d'entrées en tête de chaque module (section .modtable) : adresse Saturn de la routine -> routine, terminée par {0, 0}.
struct module_entree {
	uint32_t a;
	void (*f)(void);
};
extern const struct module_entree module_entrees[];   // défini par chaque module

enum { MODULE_ZONE_TITRE, MODULE_ZONE_SALLE };   // titre : tampon de salle (libre pendant le titre) ; salle : zone fixe
#define MODULE_ZONE_SALLE_TAILLE 16384            // fonds de salle et combats : plus gros module + marge. Mesuré (ndstool -l, 06/12) :
                                                  // 497 14 160 o, 445 11 808 o, 449 8 192 o ; ds/modules.sh lit cette valeur et
                                                  // vérifie

bool module_traduit(uint32_t n);      // le n° a une traduction (modules_liste.h, généré)
bool module_charger(uint32_t n);      // lit m<n>.bin dans sa zone (remplace le module de la zone), vide les caches
void module_titre_perdu(void);     // salle.c : le tampon va être réécrit
bool module_appeler(uint32_t a);      // routine du module chargé à l'adresse Saturn a ; false si absente
// debut + n sur 3 chiffres au moins + fin, dans d (taille octets) : chemins « PROGRAM.%03d », « m%03d.bin ». Remplace snprintf,
// qui tirait le printf complet de la libc (~35 Ko avec flottants et locale, docs/ram.md). modules.c
char *chemin_numero(char *d, uint32_t taille, const char *debut, uint32_t n, const char *fin);
extern bool salle_tampon_perdu;       // le titre a pris le tampon de salle : la salle affichée n'existe plus (main.c)

#endif
