// Salle faite au construire (dans nitro:/salles.pak, voir plus bas ; CCC_SS = n° de fichier de la carte, salle dans la carte) :
// la forme DSV2 que salle_ram_construire écrirait (salle.h), produite sur le PC par le même code (outils/diagnostic/
// verifier_salles, lancé par construire.sh), précédée de l'empreinte des octets de la RAM Saturn haute qu'il a lus.
// Sur DS, salle.c la charge si l'empreinte de ces mêmes octets en RAM est la même ; sinon la salle n'est pas affichée (alerte
// « secours » de perf.txt). docs/chargement_salles.md.
#ifndef SALLE_FICHIER_H
#define SALLE_FICHIER_H
#include <nds.h>
#include <stdint.h>

#define DSR_MAGIE "DSR3"
typedef struct {
	char magie[4];
	uint32_t empreinte;    // FNV-1a 32 des octets des plages, dans leur ordre
	uint32_t nb_plages;    // plages qui suivent l'en-tête
	uint32_t taille;       // octets de la salle (DSV2) après les plages
	uint32_t decor;        // FNV-1a 32 de la partie décor de la salle (quads 0..nb_quads_decor-1, puis off_decor..taille : entrées,
	                       // poses, n°, textures, palettes) ; 0 : pas de partage. Unique par contenu dans une carte (verifier_salles)
	uint32_t octets_plages;   // octets des plages compactées qui suivent l'en-tête (DSR3)
} DsrEnTete;
typedef struct { uint32_t adresse, longueur; } DsrPlage;   // octets de la RAM haute lus par salle_ram_construire
// Plages compactées (DSR3, 3,77 -> 0,97 Mo de ROM) : pour chaque plage, écart depuis la fin de la précédente (adresse - fin, fin
// de départ 0) puis longueur, chacun en varint (7 bits par octet, bit 7 = un octet suit, poids faibles d'abord). Fichiers DSR2
// (plages de 8 octets, en-tête de 20) : seulement les références du vérificateur (extrait/reference_salles).
#define DSR2_ENTETE 20u

#define DSR_EMPREINTE_DEBUT 0x811C9DC5u
// Empreinte h prolongée par les octets des plages p[0..n-1] en RAM haute (page prêtée : sa page rendue, comme salle_ram.c).
uint32_t salle_fichier_empreinte(uint32_t h, const DsrPlage *p, uint32_t n);
// --- Fichier unique nitro:/salles.pak (fait par verifier_salles au construire ; docs/chargement_salles.md §6) ---------------
// Ouvert une fois, jamais fermé (aucun fopen au chargement d'une salle). Contenu :
//   PakEnTete ; pour chaque carte : PakCarte, ses PakSalle, puis ses salles (DsrEnTete, plages, salle DSV2), les pixels de ses
//   textures (format de la carte, 4 bits) et leur index, les plans de ses groupes.
// Décor commun : une salle dont le décor est celui d'une autre salle de la carte (PakSalle.proprio) ne garde que son en-tête DSV2
// et sa partie propre (quads des modèles, modèles, acteurs, sommets directs, juste après l'en-tête) ; le reste est lu dans la
// salle proprio (salle_fichier_lire recolle les morceaux).
#define PAK_MAGIE "SPK1"
#define PAK_FICHIERS 128             // n° de fichier de la carte (PROGRAM.0xx)
#define PAK_SALLES_MAX 64            // salles d'une carte
#define PAK_TEXTURES 512             // n° de texture d'une carte (descripteurs 0x0607F800)
#define PAK_GROUPE_MAX 5             // salles d'un groupe (salle.c GROUPE_MAX)
typedef struct { char magie[4]; uint32_t carte[PAK_FICHIERS]; } PakEnTete;   // carte[f] : bloc de la carte f, 0 : absente
// Index des textures : PAK_TEXTURES u32, position des pixels dans le pak (0 : absente) ; textures : taille réelle, demi : réduites
// de moitié (reglages/reductions.xml ; 0 : aucune dans la carte).
typedef struct { uint16_t nb_salles, rien; uint32_t textures, demi; } PakCarte;
// dsr : DsrEnTete de la salle (0 : absente) ; plan : groupe préparé en entrant dans cette salle, 0 : aucun. Plan : u8 nb, u8 nb_demi,
// u16 liste[nb] (salles globales gardées, elle d'abord), u16 demi[nb_demi] (n° des textures réduites dans ce groupe).
// proprio : salle de la carte dont elle prend le décor, 0xFF : aucune.
typedef struct { uint32_t dsr, plan; uint8_t proprio, rien[3]; } PakSalle;

bool salle_pak_lire(void *d, uint32_t off, uint32_t n);
bool salle_pak_suite(void *d, uint32_t n);   // n octets qui suivent la dernière lecture (sans fseek)
// Position dans le pak des pixels de la texture numero de la carte fichier (réduite si demi) ; 0 : absente.
uint32_t salle_pak_pixels(int fichier, int numero, bool demi);
// Plan du groupe de la salle (n° dans la carte) : nombre de salles gardées (0 : pas de plan), liste, textures réduites.
int salle_pak_plan(int fichier, int salle, uint16_t *liste, uint16_t *demi, int *nb_demi);

// Salle de la carte fichier (n° de fichier) : vérifie l'empreinte. SALLE_OK (*e rempli, salle lisible par salle_fichier_lire),
// SALLE_ABSENT (pas dans le pak), SALLE_FORMAT (pak abîmé ou empreinte différente : le jeu a changé ces données).
int salle_fichier_ouvrir(int fichier, int salle, DsrEnTete *e);
// n octets de la salle ouverte (DSV2), à partir de son octet off ; faux si hors de la salle ou erreur de lecture.
bool salle_fichier_lire(uint8_t *d, uint32_t off, uint32_t n);
void salle_fichier_fermer(void);
#ifdef ZONE_HORS_DS   // vérificateur : pak qu'il écrit (NULL : aucun, tout construit) ; salle_pak_oublier après l'avoir récrit
extern const char *salle_pak_chemin;
void salle_pak_oublier(void);
#endif
// Salles prises dans un fichier / construites sur la DS depuis le démarrage (perf.txt, ligne charg), secours par cause :
// [0] fichier absent, [1] empreinte différente (le jeu a changé les données) : salle construite sur la DS ; [2] plus grand que
// la place restante du tampon : groupe refusé (plan B), sans construction DS (elle prendrait plus de place que le fichier).
extern uint32_t salle_fichiers_lus, salle_fichiers_secours, salle_secours_cause[3];
// Dernière salle construite en secours : n° de fichier x 100 + salle (perf.txt).
extern uint32_t salle_secours_derniere;

#ifdef SALLE_LUES   // outil du construire seulement (verifier_salles) : octets lus par salle_ram_construire
void salle_lues_debut(void);
void salle_lue(uint32_t a, uint32_t n);
// Plages des octets lus depuis salle_lues_debut (octets contigus seulement) ; -1 si plus de max plages.
int salle_lues_plages(DsrPlage *p, int max);
#endif

#endif
