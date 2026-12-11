// Sprites des personnages : images 4 bits d'un fichier DSS1 (outils/extraction/export_sprites.py) ou lues en RAM Saturn, rangées dans
// des cases de la zone des textures ; rendu.c les dessine à la place des commandes VDP1 du jeu (liste_vdp1.c). Comme sur Saturn,
// une seule image par case est en VRAM à la fois.
#ifndef SPRITES_H
#define SPRITES_H

#include <nds.h>
#include <stdio.h>

typedef struct {
	u16 largeur, hauteur;
	s16 dx, bas;          // bord gauche et bas du sprite par rapport au point projeté de l'objet, en pixels Saturn
	u32 off_pixels, octets;
} DssImage;

typedef struct {
	u16 nb_pas, boucle;
	u32 off_pas;          // paires [image][durée en images d'écran]
} DssSequence;

// Lecture d'une séquence d'animation.
typedef struct {
	int sequence, pas, tick;
	bool finie;           // séquence sans boucle arrivée au bout
} Animation;

// Le fichier reste ouvert : seuls l'en-tête, les descripteurs et les séquences sont en RAM ; les pixels d'une image sont lus
// au moment de la mettre en VRAM (garian.dss : 578 Ko de pixels qui ne tenaient plus en RAM avec le carnet).
typedef struct {
	u8 *donnees;          // en-tête + descripteurs, puis séquences (décalage de fichier - `decalage`)
	u32 decalage;
	FILE *fichier;
	int nb, nb_sequences;
	const DssSequence *sequences;
	const DssImage *images;
	const u16 *palette;
	// Case fixe dans la zone des textures (salle_zone_fixe), comme Garian en 0x48000 de la VRAM VDP1 : seule l'image courante y est.
	bool a_case;          // case obtenue au chargement
	u16 cx, cy;           // coin de la case dans la zone (pixel, ligne)
	int courante;         // image dans la case, -1 si aucune
	int demandee;         // image dont les pixels attendent la copie dans la case (sprites_vblank), -1 si aucune
	u16 *pixels;          // ses lignes, prêtes pour salle_zone_copier ; NULL : rien à copier
	u16 fait;             // lignes déjà copiées (copie reprise au retour vertical suivant)
	int pal_nom;          // palette de la case : nom GL sans image (banque F), créée au 1er retour vertical ; -1 si aucune
	u32 pal_fmt;          // son GFX_PAL_FORMAT
	// Garian : 16 couleurs de la table VDP1 du joueur (0x05C79000) au moment du dessin, comme le VDP1 qui la lit en dessinant
	// (flash du sol 0x0601BE4C, docs/sprites.md §6) ; celles du fichier tant que le jeu ne l'a pas écrite.
	u16 couleurs[16];
	bool pal_a_refaire;   // couleurs changées : palette réécrite au prochain retour vertical (sprites_vblank)
} Sprites;

bool sprites_charger(Sprites *s, const char *chemin);
void sprites_liberer(Sprites *s);
// Texture d'une image prête à dessiner : GFX_TEX_FORMAT, GFX_PAL_FORMAT, colonne de l'image dans la zone (1/16 de texel), taille
// de l'image en texels.
typedef struct {
	u32 fmt, pal;
	s32 du, w, h;
} SpriteTex;
// Image n du fichier (case fixe de Garian), demandée si elle n'est pas dans la case. Faux : rien à dessiner.
bool sprites_tex(Sprites *s, int n, SpriteTex *t);
// FX VDP1 (ombre, flammes, étincelles, éclats, splash) : fx.bin chargé une fois ; entrée de la file 0x060E8F00.
typedef struct {
	u16 sens, pm, pal, src, w3;
	s16 prof, xa, ya, xc, yc;
} FxEntree;
bool sprites_fx_charger(const char *chemin);
void sprites_fx_lire(u32 q, FxEntree *x);
// Texture d'une entrée lue par sprites_fx_lire ; perso : sprites de Garian, dont la case fixe sert aux entrées de l'image VDP1
// 0x48000 (images rémanentes). Faux : image pas encore en VRAM.
bool sprites_fx_tex(const FxEntree *x, Sprites *perso, SpriteTex *t);
// Images d'effet d'un module (PROGRAM.500, service 0x2602BC de saturn_rt.c), slot 0..2 : flux LZSS en RAM Saturn (`flux`, `taille` octets) destiné
// à la VRAM VDP1 `vram`, palette (`pal_octets`) copiée de `pal_ram` vers `pal_vram`. Valable tant que le module n° `module` est chargé.
// paliers : 0, sinon palettes 1..paliers-1 tirées de la première, chacune plus sombre d'un cran par composante (PROGRAM.497, 0x261798).
void sprites_fx_slot(int slot, u32 module, u32 vram, u32 flux, u32 taille, u32 pal_vram, u32 pal_ram, u32 pal_octets, u32 paliers);
// Commande VDP1 « sprite agrandi » d'un module, lue en RAM Saturn à l'adresse q (PROGRAM.497 : roses), comme une entrée de la file
// (prof : profondeur notée). Faux si la commande n'est pas un sprite agrandi à deux coins.
bool sprites_vdp1_lire(u32 q, s32 prof, FxEntree *x);
// Texture de l'image courante d'un objet sprite du jeu (PNJ, compagnon) lue dans la RAM Saturn : fichier de sprites (+0x60),
// image (+0x64), palette (+0x24) ; image demandée dans la case de l'objet si elle n'y est pas. Faux : rien à dessiner.
bool sprites_ram_tex(u32 objet, SpriteTex *t);
// Vrai si l'objet a une case dont la 1re image n'est pas encore copiée (sprites_ram_tex ne la donne pas).
bool sprites_ram_pas_servie(u32 objet);
// Envoie en VRAM les images demandées pendant l'image : à appeler juste après swiWaitForVBlank (voir sprites.c).
void sprites_vblank(void);
// Écran GAME OVER (images.c) écrit en banque B, moitié haute de la zone des textures : effets, case de Garian et décor à recopier.
void sprites_vram_perdue(void);
// Décalage de couleur changé : palettes des images en VRAM refaites (palettes.c, au retour vertical).
bool sprites_palettes_refaire(void);   // faux : fenêtre du retour vertical passée, à refaire au suivant
// Vide le cache (changement de salle : les fichiers de sprites en RAM changent).
void sprites_ram_oublier(void);
// Début d'une image rendue : les cases des objets non dessinés depuis 2 images peuvent être reprises (sprites.c, case_evincer).
void sprites_ram_image(void);
// Diagnostic : sprites dessinés et échecs (données invalides ou VRAM pleine) depuis l'appel précédent, puis remise à zéro.
void sprites_ram_compteurs(int *dessines, int *echecs);

// Animations (moteur Saturn, routine 0x06011230) : une séquence est une liste de pas [numéro de frame][durée].
// Le pas lu est celui de l'appel ; ensuite le compteur de pas augmente de `incr` et, quand il atteint la durée (127 =
// pour toujours), on passe au pas suivant (boucle, ou fin de séquence). Renvoie le numéro de frame ; l'image à
// afficher est 2 * frame + 1 si Garian regarde vers la droite ou le bas de l'écran, sinon 2 * frame.
void animation_lancer(Animation *a, int sequence);
int animation_avancer(const Sprites *s, Animation *a, int incr);

#endif
