// Palettes des textures 3D (décor, sprites) changées par le jeu après leur envoi en VRAM : palettes VDP1 animées et décalage de
// couleur VDP2 de l'écran des sprites. palettes.c, docs/fx_palettes.md.
#ifndef PALETTES_H
#define PALETTES_H

#include <nds.h>

// Écriture du jeu en VRAM VDP1 0x05C77000-0x05C78FFF (palettes 16 couleurs n = 0..255, 32 octets) : MATERIEL_ECRIRE, saturn_rt.h.
void palettes_lut_ecrire(uint32_t a, uint32_t v, int taille);
// Palette DS (16 couleurs, couleur 0 à 0) d'une texture du décor de palette jeu n : palette animée si le jeu l'a changée, sinon
// base (NULL : lue dans la table B 0x060FE1E4), puis décalage de couleur. n < 0 : base seule (texture d'une autre carte).
void palettes_salle(int n, const u16 *base, u16 *d);
// Fondu du jeu fait par la luminosité des écrans (REG_MASTER_BRIGHT, vdp2_rendu.c), hors écran titre : vrai si CLOFEN = 0x7F, CLOFSL
// identique pour tous et COA (ou COB) R = G = B ; ou si COA G = B est encore la valeur écrite par le fondu 0x0600C8D6 (CLOFEN 0x7F ou 0x7E,
// palettes_fondu_ecrit). *niveau : -16 (noir) .. 16 (blanc). Dans ce cas aucun décalage n'est appliqué aux palettes ni aux fonds, sauf le rouge.
bool palettes_fondu(int *niveau);
// COAR quand il diffère de G pendant un fondu reconnu (filtre sous l'eau) : décalage rouge fixe gardé par les palettes et les fonds ; 0 sinon.
int palettes_fondu_rouge(void);
// Après chaque appel de 0x0600C8B6 (main.c) : fin des écritures du fondu de ce retour vertical (voir palettes.c).
void palettes_fondu_fin(void);
// Décalage de couleur des sprites appliqué à 16 couleurs (sprites de Garian, PNJ).
void palettes_decaler(const u16 *s, u16 *d);
// Au retour vertical, avant salle_vblank : lit le décalage de couleur (les textures envoyées ensuite le prennent).
void palettes_lire(void);
// Au retour vertical, après palettes_lire et avant salle_vblank / sprites_vblank : palettes changées refaites en VRAM (rien si rien n'a changé).
void palettes_vblank(void);

#endif
