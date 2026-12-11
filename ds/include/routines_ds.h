// Routines du programme principal de Dark Savior remplacées par notre code (ds/source/routines_ds.c), écrit depuis ce qu'elles
// font : mêmes octets de RAM (et de VRAM VDP2) que le jeu relit ensuite, et les registres que leurs appelants relisent (le reste :
// ni la pile sous r15, ni les registres de travail du jeu). Appelées à la place de la traduction par le générateur
// (REMPLACEES de outils/traduction/generer_saturn_c.py). Vérifiées hors DS contre le code du jeu sur des captures :
// outils/diagnostic/verifier_routines.py (outil local).
#ifndef ROUTINES_DS_H
#define ROUTINES_DS_H

void solide_dessous(void);   // 0x060118BE
void solide_dessus(void);    // 0x06011938
void tampon_rectangle(void);   // 0x002A4CC4
void copies_fin_image(void);   // 0x060125C8
void table_perspective(void);   // 0x06012814
void portes_voisines(void);   // 0x0601C052
void portes_table(void);      // 0x0601C05E
void textures_carte(void);    // 0x0600D7E4
void objets_afficher(void);   // 0x06018E1C
void salle_entrer(void);      // 0x0601786C
void decor_poser(uint32_t salle);   // étape 1 de 0x0601786C seule (entités du décor 0x060E4F00) : viewer

#endif
