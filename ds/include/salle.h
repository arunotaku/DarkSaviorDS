// Salle : une salle d'une carte du jeu, construite depuis la carte en RAM Saturn (salle_ram.c) dans la forme DSV2 décrite ici.
#ifndef SALLE_H
#define SALLE_H

#include <nds.h>

// Textures d'un groupe de salles (union des n°) : 206 au plus, groupe 076_02_p3 + 076_01_p3 (115 + 91, verifier_textures.txt) ;
// salle seule : 169 au plus (056_09, harnais_decor, 812 salles).
// Au-delà : un groupe échoue (SALLE_VRAM, plan B : salle seule) ; une salle seule garderait ses 206 premières (comme avant à 512).
// docs/ram.md
#define NB_TEXTURES_MAX 206

typedef struct {
	char magie[4];
	u16 echelle;          // coordonnées des quads = unités du jeu << echelle
	u16 nb_textures, nb_palettes, nb_quads, nb_quads_decor, nb_modeles, nb_acteurs, options;
	u32 off_textures, off_palettes, off_quads, off_modeles, off_acteurs;
	// Décor posé comme la Saturn (0x06017894 / 0x06018E1C : types de la carte posés par les objets de la salle) : les quads
	// 0..nb_quads_decor-1 sont les faces des types posés (coordonnées du type), puis les morceaux des faces découpées ; les quads
	// des modèles suivent (DsvModele.debut), leurs sommets directs sont indexés depuis nb_quads_decor ; chaque face posée est une entrée (DSV_DECOR_*)
	// et chaque objet une pose (x, y, z du repère DS, unités du jeu << echelle). Fil « Regrouper les salles 015 »,.
	u32 off_decor, off_poses;
	u16 nb_decor, nb_poses;
} DsvEnTete;
// Entrée du décor (u32) : face du type (quad), pose, rang de separer (faces superposées, avancées vers la caméra).
#define DSV_DECOR_QUAD(e) ((e) & 0xFFF)
#define DSV_DECOR_POSE(e) (((e) >> 12) & 0x3FF)
#define DSV_DECOR_RANG(e) (((e) >> 22) & 31)
// Face d'un groupe de faces superposées laissé entier au construire (salle_ram.c : ni zones ni contour, cavernes) : son rang est
// dessiné un peu plus près de l'oeil (rendu.c, CRAN_ENTIER_PAS) au lieu du test « égal », qui rate quand les sommets diffèrent.
#define DSV_DECOR_ENTIER 0x80000000u
#define DSV_DECOR_RANGS 32
#define DSV_DECOR(quad, pose, rang) ((u32)(quad) | (u32)(pose) << 12 | (u32)(rang) << 22)

typedef struct {
	u8 code_l, code_h;    // taille DS (0 = 8 px ... 7 = 1024 px), image complétée à une puissance de 2
	u16 largeur, hauteur, palette;
	u32 off_pixels;
} DsvTexture;

#define DSV_NUMEROS_TEXTURES 2  // options : après les sommets directs, u16 par texture = n° de texture du jeu (animation de textures)
#define DSV_SOMMETS_DIRECTS 1   // options : table des sommets des modèles directs après les acteurs

#define QUAD_DOUBLE  1    // face double : jamais éliminée
#define QUAD_INVERSE 2    // sens inversé pour le test de face arrière
#define QUAD_TRANSP  16   // semi-transparente (vitres, liquides, flammes)
#define QUAD_MESH    32   // dont « mesh » du VDP1 (bit 9 de l'attribut du jeu) ; sans lui : demi-transparente (bit 12)
// Niveau d'ombrage de la face (bits 6-7) : bits 6-7 de l'octet +6 de la face du jeu, sous-table de Gouraud de 0x06019254
// (base 16 / 13 / 9 / 6 ; 0 = aucun ombrage). Couleur des sommets dans envoyer_quad ; la rampe de distance est le brouillard (rendu.c).
#define QUAD_NIVEAU(q) (((q)->drapeaux >> 6) & 3)

typedef struct {
	u16 texture, drapeaux;
	s16 s[4][3];          // sommets (x, y, z), monde pour le décor, locaux pour un modèle
	s16 uv[4][2];         // coordonnées de texture en 1/16 de texel
} DsvQuad;

typedef struct {
	u16 debut, nombre;    // quads du modèle dans la table des quads
	u16 dessus;           // 1 : face opaque dans le plan d'une face du décor (acteur posé contre le décor, separer_acteurs) :
	                      // dessiné un peu plus près de l'oeil (rendu.c, ACTEUR_DESSUS)
} DsvModele;

#define MODELE_AUCUN 0xFFFF
#define ACTEUR_INVISIBLE 0x4000   // zone de passage vers une autre salle

typedef struct {
	u16 type, modele;
	s16 x, y, z;          // unités du jeu
	u16 drapeaux, mot5, rien;
} DsvActeur;

// Élimination du décor hors écran (rendu.c) : blocs de SALLE_BLOC faces posées consécutives, boîte englobante de chacun faite à la
// préparation du groupe (salle.c construire), pas au changement de salle. l < 0 : boîte trop grande pour un v16, bloc toujours
// dessiné.
#define SALLE_BLOC 32
#define SALLE_BLOCS_MAX 256
typedef struct { s16 x, y, z, l, h, p; } SalleBoite;

typedef struct {
	u8 *donnees;
	const DsvEnTete *et;
	const DsvTexture *textures;
	const u16 *palettes;
	const DsvQuad *quads;
	const DsvModele *modeles;
	const DsvActeur *acteurs;
	const u8 *sommets_directs; // 4 par quad de modèle : n° de sommet en RAM (bit 7 : 2e maillage), 0xFF = figé ; NULL si absent
	const u16 *numeros;        // n° de texture du jeu de chaque texture de la salle ; NULL si absent
	const u32 *decor;          // entrées du décor (DSV_DECOR), nb_decor ; dessinées par blocs (rendu.c)
	const s16 (*poses)[3];     // poses des objets du décor
	int nb_decor;
	int nb_ids;
	int *ids;                  // texture de la zone décor (salle_texture_lier) de chaque texture de la salle, dans le tampon
	s32 centre[3];             // centre du décor, unités du jeu
	u16 globale;               // n° de salle global du jeu (0x060FDD40)
	int envois_requis;         // textures du groupe à copier en VRAM avant de pouvoir dessiner cette salle (salle_prete)
	const SalleBoite *boites;  // boîte de chaque bloc de SALLE_BLOC faces posées (rendu.c, BoxTest), dans le tampon
	int nb_boites;             // 0 : plus de SALLE_BLOCS_MAX blocs, pas d'élimination
} Salle;

// Décalage d'une face superposée de rang r (separer, salle_ram.c) dans le repère DS à l'échelle e : rangs[r] (x, y, z).
void salle_rangs(int echelle, s16 rangs[DSV_DECOR_RANGS][3]);
// Face posée e du décor : quad du type + pose + rang, comme la Saturn pose le type à la place de l'objet (0x06019020).
static inline void salle_decor_quad(const DsvQuad *quads, const s16 (*poses)[3], const s16 (*rangs)[3], u32 e, DsvQuad *d) {
	const DsvQuad *t = &quads[DSV_DECOR_QUAD(e)];
	const s16 *p = poses[DSV_DECOR_POSE(e)], *r = rangs[DSV_DECOR_RANG(e)];
	*d = *t;
	for (int c = 0; c < 4; c++)
		for (int k = 0; k < 3; k++)
			d->s[c][k] = (s16)(t->s[c][k] + p[k] + r[k]);
}

// Étagère VDP1 -> DS (ETAT.md §3) : taille fixe = plus haut pic, salles seules ET groupes sans fondu (salle.c construire).
// Groupes lus dans les fichiers de salle (salles + n° de zone + boîtes des blocs + envois) : 015 et 079 refusés sous 174 Ko
// (« Plan B », verifier_salles) ; un groupe plus grand que le tampon garde ses premières salles (salle_construire) ;
// salle seule construite sur DS (secours, travail compris) : 122,6 Ko au plus (060_01). Mesure : verifier_salles (ligne
// « Groupes sans fondu »). chargeur_de_salle.md §9. À refaire quand salle_ram.c change.
#define SALLE_TAMPON_TAILLE (176 * 1024)
extern unsigned char salle_tampon[SALLE_TAMPON_TAILLE];   // tampon des salles, aussi zone de code du titre (modules.h)

// Groupe de salles préparées : la salle globale g (salle n de la carte en RAM, carte = n° de fichier - 8, 0x060FDC51) et les
// salles où le jeu passe sans fondu depuis elle, de proche en proche (liens_salles.h : portes et scripts « mode 4 »,
// docs/chargeur_de_salle.md §9), autant qu'il en tient dans le tampon et la zone décor, les plus proches d'abord. Appelé juste après l'entrée de salle du jeu (0x0601786C) quand g n'est
// pas déjà préparée. Les textures partent en VRAM au retour vertical (salle_vblank) ; celles déjà en VRAM pour la même carte
// sont gardées (cache) ; les autres sont lues dans le fichier de la carte. Renvoie false en cas d'erreur.
bool salle_construire(int carte, int g);
// Salle globale g si elle est dans le groupe préparé, NULL sinon.
Salle *salle_preparee(int g);
// Oublie le groupe (tampon pris par le titre) ; les textures déjà en VRAM restent dans le cache.
void salle_oublier(void);
// Palettes du décor refaites au retour vertical (palettes.c) : n palettes du jeu à partir de debut, toutes si tout, sinon celles
// marquées dans sales (256 bits). Renvoie le nombre de palettes revues (moins de n : retour vertical fini).
// Palettes du décor partagées : une par palette du jeu (VRAM VDP1 0x05C77000, 256 x 16 couleurs), comme la Saturn (salle.c).
#define SALLE_PALETTES 256
int salle_nb_textures(void);
int salle_palettes_refaire(int debut, int n, bool tout, const u32 *sales);
// Nombre de salles du groupe préparé (diagnostic).
int salle_nb_preparees(void);

// Cause du dernier échec de salle_construire, et place demandée dans le tampon (diagnostic de l'écran du bas, main.c).
// SALLE_VRAM : textures du groupe trop grandes pour la zone décor (salle_taille = lignes de la zone).
enum { SALLE_OK, SALLE_ABSENT, SALLE_MEMOIRE, SALLE_LECTURE, SALLE_FORMAT, SALLE_VRAM };
extern int salle_echec;
extern long salle_taille;

// Au retour vertical, juste après swiWaitForVBlank (comme sprites_vblank) : textures quittées supprimées, puis textures du
// groupe copiées en VRAM tant que le moteur 3D ne dessine pas, celles de la salle g d'abord. salle_prete : toutes les textures
// de s sont en VRAM.
void salle_vblank(void);
bool salle_prete(const Salle *s);
// Toutes les textures du groupe en VRAM, voisines comprises (main.c : le jeu attend avant d'ouvrir le fondu, comme 0x0600DAFA).
bool salle_envois_finis(void);
// Avant swiWaitForVBlank : pixels des prochaines textures à envoyer lus dans le fichier de la carte et convertis.
void salle_pixels_preparer(void);

// Zone décor fixe en VRAM des textures (salle.c) : réservée par rendu_init juste après glInit, avant toute autre texture.
void salle_zone_reserver(void);
int salle_zone_lignes(void);   // lignes de 256 pixels réservées (diagnostic)
int salle_zone_decor_haut(void);   // lignes de la zone décor prises par le groupe préparé (vérificateur des salles)
// Cases des sprites dans la place libre de la zone décor (salle.c, fin) : rectangle w x h (pixels, lignes), perdu au prochain
// rangement (salle_zone_generation change) ; format GFX_TEX_FORMAT ; copie au retour vertical (faux hors de la fenêtre de copie).
bool salle_zone_case(int w, int h, u16 *x, u16 *y);
// Case fixe de Garian (0x48000 VDP1) : prise une fois, sous le décor, jamais rendue ; faux si elle ne tient pas.
bool salle_zone_fixe(int w, int h, u16 *x, u16 *y);
u32 salle_zone_generation(void);
void salle_zone_cases_vider(void);
// Place libre refaite avec n cases gardées (x, y, largeur, hauteur) : zone moins textures du groupe, case fixe et ces cases ; les
// cases ne sont pas perdues (salle_zone_generation inchangé). Rend à la zone la place des cases lâchées (sprites.c, case_evincer).
void salle_zone_cases_garder(const u16 (*r)[4], int n);
u32 salle_zone_format(int y, int h);
// Le moteur 3D lit la VRAM des textures et des palettes à partir de la ligne LIGNE_FIN_COPIES (48 lignes avant la ligne 0,
// GBATEK « 3D Rendering ») : toute écriture des banques A, B, F se fait entre 192 et cette ligne, vérifiée avant chaque ligne
// copiée et avant chaque palette ; le reste attend le retour vertical suivant (flashs noirs : une copie commencée
// avant 215 finissait après, la 3D de l'image lisait une VRAM coupée).
#define LIGNE_FIN_COPIES 215
// Garde d'un morceau court (une ligne copiée, une palette de 16 mots : quelques µs) : commencé avant la ligne 214, fini avant 215.
// Avec « < 215 », un morceau commencé à 214,9 finissait à 215 : 14 écritures finies à 215 pendant l'attaque spéciale de Bilan
// (perf.txt d'Aru, vraie DS), lignes noires en haut.
// salle_noir : écran entièrement noir ou blanc (luminosité, main.c ecran_cache) : rien n'est visible, la fenêtre est toute l'image.
extern bool salle_noir;
static inline bool salle_fenetre(void) { u16 v = REG_VCOUNT; return salle_noir || (v >= 192 && v < LIGNE_FIN_COPIES - 1); }
// RÈGLE (docs/affichage_ds.md §2) : aucun glColorTableEXT / glColorSubTableEXT hors de salle_palette (libnds coupe E, F, G jusqu'à
// 273 µs : lignes noires en haut de l'écran sur vraie DS).
// Seule écriture des palettes 3D (banque F) : nom GL sans image créé la 1re fois (*nom < 0, *fmt = son GFX_PAL_FORMAT), réécrit
// ensuite ; faux hors de la fenêtre (rien écrit, à refaire au retour vertical suivant).
bool salle_palette(int *nom, u32 *fmt, const u16 *c);
// Copie (reprise) : *fait = lignes déjà copiées ; vrai quand le rectangle est entier.
bool salle_zone_copier(int x, int y, int w, int h, const u8 *src, u16 *fait);
// Zone des effets (448 lignes après le décor et les cases, comme 0x58000-0x76FFF de la VRAM VDP1) : rectangle w x h rangé à
// la demande, faux si la zone est pleine (la vider puis réessayer). Au plus SALLE_FX_PLACES images à la fois : nombre d'entrées
// de la table des images d'effets 0x06029C1C (PROGRAM.005, 79 entrées, 67 images).
#define SALLE_FX_PLACES 79
bool salle_zone_effet(int w, int h, u16 *x, u16 *y);
void salle_zone_effets_vider(void);
// Contenu de la zone perdu (écran GAME OVER) : textures du décor à renvoyer à la prochaine construction, places gardées.
void salle_zone_perdue(void);
// Dessin : texture k de la zone (Salle.ids) choisie pour les faces suivantes (GFX_TEX_FORMAT, GFX_PAL_FORMAT). Les uv des faces
// sont divisés par 2 si demi, puis du leur est ajouté (place de l'image dans la bande).
void salle_texture_lier(int k, s16 *du, int *demi);

#endif
