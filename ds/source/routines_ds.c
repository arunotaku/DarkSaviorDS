// Routines du programme principal de Dark Savior remplacées par notre code (routines_ds.h) : écrit depuis ce qu'elles font, pas
// recopié instruction par instruction. Chaque fonction donne le même résultat que la routine du jeu pour ce qui est relu ensuite
// (RAM, VRAM VDP2, registres lus par les appelants), vérifié hors DS sur des captures (outils/diagnostic/verifier_routines.py).
#if defined(ARM9)
#include <nds.h>
#endif
#include "saturn_rt.h"
#include "routines_ds.h"
#include "liste_vdp1.h"
#if defined(ARM9) && !defined(ROUTINES_ESSAI)
#include "perf.h"
#define LV_MESURE PERF   // temps de 0x06018E1C (liste VDP1 comprise) : colonne « liste » de perf.txt
#else
#define LV_MESURE 0
#endif

// ---------------------------------------------------------------------------------------------------------------------------------
// Acteurs solides (caisses, blocs de glace...) : celui sur lequel un objet se pose, ou contre lequel sa tête bute.
// Objets du jeu : table de 0x100 octets par objet depuis 0x060DEF00, finie par un objet dont le mot +8 est négatif. Boîte d'un objet
// en +0x40 : x0, y0 (pieds), z0, x1, y1 (tête), z1, demi-mots signés ; le jeu les compare sans signe (valeurs étendues sur 32 bits).
// Un objet est un acteur solide si l'octet +0xA n'a pas son bit 7 et si l'octet +8 a le bit 0x20 ou 0x40 mais pas le bit 2.
// Objet qui cherche : r4 n'est pas lu, c'est l'objet GBR ; il ne cherche rien si son octet +8 n'a ni 0x20 ni 0x40.
// ---------------------------------------------------------------------------------------------------------------------------------
#define OBJETS 0x060DEF00u
#define OBJET_TAILLE 0x100u
#define OBJETS_FIN 0x060E4F00u   // entités du décor ensuite (aucune fin de table au-delà n'est vue)
#define BOITE 0x40u

typedef struct {
	uint32_t x0, y0, z0, x1, y1, z1;
} Boite;

// Demi-mot signé o d'un objet (pointeur sur la table, sinon rd16s)
static inline uint32_t objet16(const ram8 *t, uint32_t o) {
	return t ? (uint32_t)(int32_t)(int16_t)RAM_L16A(t + (o - OBJETS)) : rd16s(o);
}

static inline Boite boite_lire(const ram8 *t, uint32_t o) {
	const uint32_t b = o + BOITE;
	return (Boite){objet16(t, b), objet16(t, b + 2), objet16(t, b + 4), objet16(t, b + 6), objet16(t, b + 8), objet16(t, b + 10)};
}

// Plus petit écart vertical entre l'objet GBR et un acteur solide qui le recouvre en x et z (strictement), sous ses pieds
// (dessous) ou au-dessus de sa tête : écart et objet trouvé (0 : aucun). false : l'objet GBR ne cherche pas.
static bool solide_chercher(bool dessous, uint32_t *ecart, uint32_t *trouve) {
	if (!(rd8(GBR + 8) & 0x60))
		return false;
	const ram8 *t = saturn_bloc(OBJETS, OBJETS_FIN - OBJETS);
	const Boite moi = boite_lire(NULL, GBR);
	uint32_t meilleur = 0xFFFFFFFFu, objet = 0;
	for (uint32_t o = OBJETS;; o += OBJET_TAILLE) {
		if (o >= OBJETS_FIN)
			t = NULL;
		const uint32_t etat = t ? RAM_L32A(t + (o + 8 - OBJETS)) : rd32(o + 8);
		if ((int32_t)etat < 0)
			break;
		const uint32_t b8 = etat >> 24, b10 = (etat >> 8) & 0xFF;
		if ((b10 & 0x80) || !(b8 & 0x60) || (b8 & 2))
			continue;
		const Boite s = boite_lire(t, o);
		uint32_t e;
		if (dessous) {   // le dessus de l'acteur sous les pieds de l'objet
			if (s.y1 > moi.y0)
				continue;
			e = moi.y0 - s.y1;
		} else {         // le dessous de l'acteur au-dessus de la tête de l'objet
			if (moi.y1 > s.y0)
				continue;
			e = s.y0 - moi.y1;
		}
		if (s.x0 < moi.x1 && s.z0 < moi.z1 && moi.x0 < s.x1 && moi.z0 < s.z1 && e < meilleur) {
			meilleur = e;
			objet = o;
		}
	}
	*ecart = meilleur;
	*trouve = objet;
	return true;
}

// 0x060118BE (appelée par 0x06011858, pour chaque objet qui tombe) : r8 = écart (0 si l'objet ne cherche pas, 0xFFFFFFFF si aucun
// acteur), r13 = acteur trouvé, -0x40 sinon.
void solide_dessous(void) {
	uint32_t e = 0, o = 0;
	solide_chercher(true, &e, &o);
	R[8] = e;
	R[13] = o ? o : 0xFFFFFFC0u;
}

// 0x06011938 (appelée par 0x0601187C, pour chaque objet qui monte) : r8 comme ci-dessus, r13 = boîte de l'acteur trouvé (objet +
// 0x40) ; sans acteur trouvé, r13 ne change pas.
void solide_dessus(void) {
	uint32_t e = 0, o = 0;
	if (solide_chercher(false, &e, &o) && o)
		R[13] = o + BOITE;
	R[8] = e;
}

// ---------------------------------------------------------------------------------------------------------------------------------
// 0x2A4CC4 (PROGRAM.004, fenêtres : 0x2A6594, à chaque image) : remplit un rectangle d'un tampon de cases de 16 bits. Tampon r4, de
// largeur r5 et hauteur r6 cases ; colonne de départ r7 ; sur la pile : ligne de départ, nombre de colonnes, nombre de lignes, valeur
// (16 bits bas). Cases hors du tampon (colonne ou ligne < 0 ou au-delà, calculées sur 32 bits signés) laissées. Rien d'autre n'est
// relu (r8-r15 inchangés).
// ---------------------------------------------------------------------------------------------------------------------------------
static inline int64_t plus_grand(int64_t a, int64_t b) { return a > b ? a : b; }
static inline int64_t plus_petit(int64_t a, int64_t b) { return a < b ? a : b; }

void tampon_rectangle(void) {
	const uint32_t tampon = R[4], pile = R[15];
	const int32_t largeur = (int32_t)R[5], hauteur = (int32_t)R[6], x0 = (int32_t)R[7];
	const int32_t y0 = (int32_t)rd32(pile), colonnes = (int32_t)rd32(pile + 4), lignes = (int32_t)rd32(pile + 8);
	const uint32_t valeur = rd32(pile + 12) & 0xFFFFu;
	if (colonnes <= 0 || lignes <= 0)
		return;
	const int64_t xa = plus_grand(x0, 0), xb = plus_petit((int64_t)x0 + colonnes - 1, (int64_t)largeur - 1);
	const int64_t ya = plus_grand(y0, 0), yb = plus_petit((int64_t)y0 + lignes - 1, (int64_t)hauteur - 1);
	if (xa > xb)
		return;
	const uint32_t n = (uint32_t)(xb - xa + 1);
	for (int64_t y = ya; y <= yb; y++) {
		const uint32_t a = tampon + 2 * ((uint32_t)xa + (uint32_t)y * (uint32_t)largeur);
		ram8 *p = (a & 1) ? NULL : saturn_bloc(a, 2 * n);
		if (p)
			for (uint32_t i = 0; i < n; i++)
				RAM_E16A(p + 2 * i, valeur);
		else
			for (uint32_t i = 0; i < n; i++)
				wr16(a + 2 * i, valeur);
	}
}

// ---------------------------------------------------------------------------------------------------------------------------------
// 0x060125C8 (fin d'image : service 0x0601257C de saturn_rt.c) : vide la file des copies de fin d'image. Entrées de 12 octets depuis
// 0x060F5F00 (source, destination, taille en octets), nombre en 0x060FE1C0 ; la place de la prochaine entrée (0x060FE1BC) revient au
// début. Source en RAM haute (octet haut 0x06) : DMA du SCU (service 0x06012666 : r1 source, r2 destination, r3 taille) ; sinon
// copie par mots de taille / 4 mots (carte NBG0 des fenêtres vers la VRAM VDP2 à chaque image), en bloc quand c'est possible. Le
// nombre finit à 0 (inchangé s'il était négatif). Taille < 4 jamais vue (le jeu ne s'arrêterait plus). Rien d'autre n'est relu.
// ---------------------------------------------------------------------------------------------------------------------------------
#define COPIES 0x060F5F00u
#define COPIES_SUITE 0x060FE1BCu
#define COPIES_NOMBRE 0x060FE1C0u

void copies_fin_image(void) {
	wr32(COPIES_SUITE, COPIES);
	int32_t n = (int32_t)rd32(COPIES_NOMBRE);
	for (uint32_t e = COPIES; n > 0; n--, e += 12) {
		const uint32_t source = rd32(e), destination = rd32(e + 4), taille = rd32(e + 8);
		if (source >> 24 == 0x06) {
			R[1] = source;
			R[2] = destination;
			R[3] = taille;
			CALL(A(0x06012666u));
		} else {
			const uint32_t mots = taille >> 2;
			if (!saturn_copier(destination, source, 4 * mots))
				for (uint32_t i = 0; i < 4 * mots; i += 4)
					wr32(destination + i, rd32(source + i));
		}
	}
	wr32(COPIES_NOMBRE, (uint32_t)n);
}

// ---------------------------------------------------------------------------------------------------------------------------------
// 0x06012814 (focale r1 : opcodes de zoom 0x56-0x59 des scripts, entrées en scène) : focale notée en 0x060DE010 (16 bits), table de
// perspective en 0x06014518 : 3071 mots, le k-ième (k depuis 1) = (focale sur 32 bits, moitiés échangées) / k, quotient signé
// tronqué. 65536 / focale (diviseur du SH-2 : quotient borné aux 32 bits signés, focale nulle -> 0x7FFFFFFF) en 0x060FE1F4, et
// laissé dans le diviseur : la routine 0x0600DD1E, confiée ensuite au SH-2 esclave (service 0x0601262E, r0) et attendue
// (0x0601263A), le relit. Rien d'autre n'est relu (l'état de l'interpréteur de script est en RAM).
// ---------------------------------------------------------------------------------------------------------------------------------
#define PERSPECTIVE A(0x06014518u)
#define PERSPECTIVE_N 3071u

void table_perspective(void) {
	const uint32_t focale = R[1];
	wr16(0x060DE010u, focale);
	const int32_t n = (int32_t)(focale << 16 | focale >> 16);
	ram8 *p = saturn_bloc(PERSPECTIVE, 4 * PERSPECTIVE_N);
	for (uint32_t k = 1; k <= PERSPECTIVE_N; k++) {
#if defined(ARM9)
		REG_DIVCNT = DIV_32_32;   // diviseur de la DS : un calcul complet par tour (rien d'autre ne s'intercale)
		REG_DIV_NUMER_L = n;
		REG_DIV_DENOM_L = (int32_t)k;
		while (REG_DIVCNT & DIV_BUSY)
			;
		const uint32_t q = (uint32_t)REG_DIV_RESULT_L;
#else
		const uint32_t q = (uint32_t)(n / (int32_t)k);
#endif
		if (p)
			RAM_E32A(p + 4 * (k - 1), q);
		else
			wr32(PERSPECTIVE + 4 * (k - 1), q);
	}
	wr32(0xFFFFFF00u, focale);    // diviseur du SH-2 (DVSR) : diviseur
	wr32(0xFFFFFF04u, 0x10000u);  // dividende (DVDNT) : lance la division
	wr32(0x060FE1F4u, rd32(0xFFFFFF1Cu));   // quotient (DVDNTL)
	R[0] = A(0x0600DD1Eu);
	CALL(A(0x0601262Eu));
	CALL(A(0x0601263Au));
}

// ---------------------------------------------------------------------------------------------------------------------------------
// 0x0601C052 (boucle d'image 0x0601B964, dans toutes les salles) : préchargement de la carte d'une salle voisine. Deux tables de
// portes (0x06021CA8 puis 0x0602298E ; 0x0601C05E : une table r2) : entrées de 6 octets (salle sur 16 bits signés, x en +2, z en +4
// sur 8 bits signés, en cases de 16), par paires (les deux côtés d'une porte : entrée paire avec la suivante, impaire avec la
// précédente), fin 0xFFFF. Première entrée de la salle courante (*0x060FDD40) près du joueur (|x - x joueur / 16| < 16, de même en
// z ; position décalée sans signe) dont l'autre côté mène à une carte (octet signé de 0x06020348 + 8 x salle) ni courante
// (*0x060FDC51) ni déjà notée (*0x060FDC52) : le lecteur est interrogé (vecteur *0x06002044, une tranche de lecture) ; libre (r0
// non nul), la carte est notée en 0x060FDC52 et sa lecture lancée en RAM basse (vecteur *0x0600202C : r4 = carte + 10, r5 =
// 0x00200000 ; sur DS noté seulement, saturn_precharge_porte). Une porte au plus par table. Aucun registre relu ensuite.
// ---------------------------------------------------------------------------------------------------------------------------------
#define PORTES_A A(0x06021CA8u)
#define PORTES_B A(0x0602298Eu)
#define PORTES_CARTES A(0x06020348u)
#define SALLE_COURANTE 0x060FDD40u
#define CARTE_COURANTE 0x060FDC51u
#define CARTE_NOTEE 0x060FDC52u
#define LECTEUR_ETAT 0x06002044u      // vecteur : état du lecteur (r0 = 1 libre)
#define LECTEUR_LANCER 0x0600202Cu    // vecteur : lecture asynchrone de r4 en r5
#define CARTE_VOISINE 0x00200000u

static inline bool porte_proche(uint32_t case_porte, uint32_t joueur) {
	uint32_t d = case_porte - joueur;
	if ((int32_t)d < 0)
		d = 0u - d;
	return d < 16;
}

void portes_table(void) {
	const uint32_t x = rd16s(0x060DEF00u) >> 4, z = rd16s(0x060DEF04u) >> 4;
	const uint32_t salle = rd16s(SALLE_COURANTE), courante = rd8s(CARTE_COURANTE), notee = rd8s(CARTE_NOTEE);
	uint32_t e = R[2];
	for (uint32_t impaire = 0;; impaire ^= 1, e += 6) {
		const uint32_t s = rd16s(e);
		if (s == 0xFFFFFFFFu)
			return;
		if (s != salle || !porte_proche(rd8s(e + 2), x) || !porte_proche(rd8s(e + 4), z))
			continue;
		const uint32_t autre = impaire ? e - 6 : e + 6;
		const uint32_t carte = rd8s(PORTES_CARTES + 8 * rd16s(autre));
		if (carte == courante || carte == notee)
			continue;
		CALL(rd32(LECTEUR_ETAT));
		if (!R[0])
			return;
		wr8(CARTE_NOTEE, carte);
		R[4] = carte + 10;
		R[5] = CARTE_VOISINE;
		saturn_precharge_porte = true;   // lecture notée seulement (saturn_rt.c, lecture_lancer)
		CALL(rd32(LECTEUR_LANCER));
		saturn_precharge_porte = false;
		return;
	}
}

void portes_voisines(void) {
	R[2] = PORTES_A;
	CALL(A(0x0601C05Eu));   // portes_table (par l'adresse du jeu, comme ses appelants)
	R[2] = PORTES_B;
	portes_table();
}

// ---------------------------------------------------------------------------------------------------------------------------------
// 0x0600D7E4 (chargeur de salle, carte neuve) : si l'octet 0x060FDC54 n'est pas nul, l'image des textures de la carte (RAM basse
// 0x00200800-0x0023FFFF, 254 Ko) est échangée avec la VRAM VDP1 0x05C08000 (demi-mot 0x06002022 non nul : 1 dans l'état de départ
// et toutes les captures) ou y est copiée ; puis animations de textures (vecteur *0x06024030) et palettes animées (0x0601E374). Sur
// DS la VRAM VDP1 n'est pas gardée à ces adresses (lue 0, écritures perdues : saturn_rt.h, MATERIEL_*) et sprites.c prend les
// pixels dans salles.pak : l'échange met la RAM basse à zéro, la copie ne change rien. Traduite, c'était 65 024 tours de 4 accès.
// ---------------------------------------------------------------------------------------------------------------------------------
#define TEXTURES_CARTE 0x00200800u
#define TEXTURES_TAILLE 0x3F800u

void textures_carte(void) {
	if (!rd8(0x060FDC54u))
		return;
	if (rd16s(0x06002022u)) {
		ram8 *p = saturn_bloc(TEXTURES_CARTE, TEXTURES_TAILLE);
		if (p)
			for (uint32_t i = 0; i < TEXTURES_TAILLE; i += 4)
				RAM_E32A(p + i, 0);
		else
			for (uint32_t i = 0; i < TEXTURES_TAILLE; i += 4)
				wr32(TEXTURES_CARTE + i, 0);
	}
	R[0] = rd32(0x06024030u);
	CALL(R[0]);
	R[0] = A(0x0601E374u);
	CALL(A(0x0601E374u));
}

// ---------------------------------------------------------------------------------------------------------------------------------
// 0x06018E1C (0x0600D962, à chaque image de logique) : affichage des objets. Le SH-2 esclave fait 0x06013E28 (service 0x0601262E, r0)
// pendant que le tampon 0x060F1700 (0x1800 octets) est mis à zéro et que le curseur 0x060FE1D4 revient à 0x060DE100 ; puis il fait
// 0x06018EF6. Objets (table 0x060DEF00, comme plus haut) puis entités du décor (0x060E4F00, 32 octets chacune, même fin) : laissés
// si l'octet +0xA a le bit 7 ou l'octet +9 le bit 0. Sprite (+9 bit 3) : 0x06014388 (r9 = objet) dit s'il est hors de l'écran (T) ;
// sinon 0x0601936E (traduite) écrit sa commande à la place du curseur 0x060FE170 et sa clé à celle de 0x060FE1D4. Modèle 3D (objets)
// ou entité du décor : projection et faces refaites par liste_vdp1.c (0x06013E7A / 0x06017518 puis 0x06019020 ; esclave
// 0x06018EF6 : lv_esclave), dans la liste VDP1 de la DS ; bit 0x10 de +0xB (« à l'écran », lu par l'opcode de script 0xA4) effacé
// par la projection, posé pour un objet gardé. Les curseurs 0x060FE170 / 0x060FE1D4 suivent les commandes de la liste maître (faces
// comprises), comme sur Saturn : la place et la clé d'un sprite, le test de liste pleine. Fin : couleur de fond 0x05E3FFFC à 0x7FFF
// le temps de l'attente de l'esclave (0x0601263A), puis 992. Registres : r9 = l'entité qui finit la table du décor, r10 / r13 =
// curseurs rangés après le dernier objet dessiné (ceux du jeu).
// ---------------------------------------------------------------------------------------------------------------------------------
#define DECOR 0x060E4F00u
#define DECOR_TAILLE 32u
#define AFFICHAGE_TAMPON 0x060F1700u
#define AFFICHAGE_TAMPON_TAILLE 0x1800u
#define CURSEUR_A 0x060FE170u
#define CURSEUR_B 0x060FE1D4u

static inline bool objet_affichable(uint32_t etat) {   // mot +8 : octet +9 bit 0, octet +0xA bit 7
	return !(etat & 0x00018000u);
}

void objets_afficher(void) {
#if LV_MESURE
	const u32 t_liste = cpuGetTiming();
#endif
	R[0] = A(0x06013E28u);
	CALL(A(0x0601262Eu));
	ram8 *p = saturn_bloc(AFFICHAGE_TAMPON, AFFICHAGE_TAMPON_TAILLE);
	if (p)
		for (uint32_t i = 0; i < AFFICHAGE_TAMPON_TAILLE; i += 4)
			RAM_E32A(p + i, 0);
	else
		for (uint32_t i = 0; i < AFFICHAGE_TAMPON_TAILLE; i += 4)
			wr32(AFFICHAGE_TAMPON + i, 0);
	wr32(CURSEUR_B, 0x060DE100u);
	CALL(A(0x0601263Au));
	R[0] = A(0x06018EF6u);
	CALL(A(0x0601262Eu));
	lv_debut();
	lv_esclave();   // 0x06018EF6 (SH-2 esclave)
	uint32_t r10 = rd32(CURSEUR_A), r13 = 0x060DE100u;
	for (uint32_t o = OBJETS;; o += OBJET_TAILLE) {
		const uint32_t etat = rd32(o + 8);
		if ((int32_t)etat < 0)
			break;
		if (!objet_affichable(etat))
			continue;
		R[9] = o;
		if (etat & 0x00080000u) {   // sprite
			R[0] = A(0x06014388u);
			CALL(A(0x06014388u));
			if (T)
				continue;
			lv_curseurs_ecrire();
			const uint32_t cmd = rd32(CURSEUR_A), cle = rd32(CURSEUR_B);
			R[9] = o;
			CALL(A(0x0601936Eu));
			if (R[10] == cmd + 32u)   // commande gardée par 0x060192D0 (clé < 0xC00, liste pas pleine)
				lv_sprite(o, cmd, rd16s(cle) & 0xFFFF);
		} else
			lv_objet(o, false);
		lv_curseurs_ecrire();
		r10 = rd32(CURSEUR_A);
		r13 = rd32(CURSEUR_B);
	}
	const uint32_t fin = lv_decor();   // entités du décor (0x060E4F00)
	if (fin)
		R[9] = fin;
	lv_curseurs_ecrire();
	if (rd32(CURSEUR_A) != r10) {   // faces du décor : curseurs rangés après la dernière (0x06018ED2)
		r10 = rd32(CURSEUR_A);
		r13 = rd32(CURSEUR_B);
	}
	R[10] = r10;
	R[13] = r13;
	wr16(0x05E3FFFCu, 0x7FFFu);
	CALL(A(0x0601263Au));
	wr16(0x05E3FFFCu, 992u);
#if LV_MESURE
	perf_liste += cpuGetTiming() - t_liste;
#endif
}

// ---------------------------------------------------------------------------------------------------------------------------------
// 0x0601786C (chargeur de salle 0x0600DC74, r0 = salle dans la carte) : entrée dans une salle. Aucun registre relu ensuite (r0 et r14
// repris sur la pile par l'appelant, T réécrit avant d'être lu).
//  1. Entités du décor (0x060E4F00, 32 octets) depuis la liste de la salle : listes de la carte en *0x060FE1DC (6 octets par salle :
//     entités, -, drapeaux ; décalages en mots), types en *0x060FE1E0 (16 octets par type). Fiche de 8 octets : x, y, z (cases de 4
//     unités), type (15 bits). Fin de liste (mot négatif) : écrit en +8 de l'entité suivante.
//  2. Grille de collision 128 x 128 : cinq couches d'un octet par case (0xFF vide), lues comme trois blocs empilés : le bloc posé
//     au sol (jusqu'à la hauteur A), puis [B, C], puis [D, E]. A = 0xFE : bloc du sol à retirer à la fin (étape 4).
//  3. Formes des entités (+0x14 > 0, octet +0xA sans bit 7) : paires (bas, haut) par case, compressées (n >= 0 : n + 2 fois la
//     paire suivante, n < 0 : -n paires), décompressées en 0x0602A000 puis ajoutées à la grille à la hauteur de l'entité (y / 8),
//     ligne par ligne ; cases hors de la grille (colonne ou ligne au-delà de 127) laissées.
//  4. Cases dont A vaut 0xFE : les blocs descendent d'un cran.
//  5. Plan des drapeaux de la salle (0x002EF004, 0xC000 octets), compressé (n >= 0 : n + 3 fois l'octet suivant, n < 0 : -n
//     octets) ; la dernière suite peut dépasser.
//  6. Lien de la salle (0x060FE124-0x060FE129) : voir salle_lien.
// ---------------------------------------------------------------------------------------------------------------------------------
#define SALLE_LISTES 0x060FE1DCu
#define SALLE_TYPES 0x060FE1E0u
#define DECOR_PLEIN 0x06164F00u
#define GRILLE 0x002DB004u          // couche A ; B, C, D, E toutes les 0x4000 octets
#define GRILLE_COUCHE 0x4000u
#define GRILLE_VIDE 0xFFu
#define GRILLE_RETIRER 0xFEu
#define FORMES 0x0602A000u          // formes décompressées
#define DRAPEAUX 0x002EF004u
#define DRAPEAUX_TAILLE 0xC000u

static void decor_construire(uint32_t salle) {
	const uint32_t listes = rd32(SALLE_LISTES), types = rd32(SALLE_TYPES);
	uint32_t fiche = listes + (rd16s(listes + 6 * salle) << 1);
	for (uint32_t e = DECOR;; fiche += 8) {
		const uint32_t x = rd16s(fiche);
		if ((int32_t)x < 0) {
			wr32(e + 8, x);
			return;
		}
		const uint32_t type = types + ((rd16s(fiche + 6) & 0x7FFFu) << 4);
		wr16(e, x << 2);
		wr32(e + 8, 0);
		wr16(e + 2, rd16s(fiche + 2) << 2);
		wr16(e + 4, rd16s(fiche + 4) << 2);
		wr32(e + 0x10, types + ((rd16s(type) & 0xFFFFu) << 1));
		wr32(e + 0x1C, types + ((rd16s(type + 4) & 0xFFFFu) << 1));
		const uint32_t forme = rd16s(type + 6) & 0xFFFFu;
		wr32(e + 0x14, forme ? types + (forme << 1) : 0);   // forme dans la grille (0 : aucune)
		wr32(e + 0x18, types + ((rd16s(type + 8) << 16) | (rd16s(type + 10) & 0xFFFFu)));
		e += DECOR_TAILLE;
		if (e >= DECOR_PLEIN)   // table pleine : le jeu s'arrête là (jamais vu)
			for (;;)
				;
	}
}

void decor_poser(uint32_t salle) {   // viewer : entités du décor de la salle, sans le reste de 0x0601786C
	decor_construire(salle);
}

// Ajoute le bloc [bas, haut] aux trois blocs d'une case (k : A, B, C, D, E).
static void case_ajouter(uint8_t k[5], uint32_t bas, uint32_t haut) {
	uint8_t *const sol = &k[0], *const bas2 = &k[1], *const haut2 = &k[2], *const bas3 = &k[3], *const haut3 = &k[4];
	if (bas == 0) {   // posé au sol
		if (*sol != GRILLE_VIDE && *sol != GRILLE_RETIRER && *sol >= haut)
			return;
	} else {
		if (*sol == GRILLE_VIDE) {   // case vide : il devient le bloc du sol
			*sol = (uint8_t)haut;
			return;
		}
		if (bas > *sol) {   // au-dessus du bloc du sol
			if (bas > *haut2) {   // au-dessus du 2e : le 3e s'étend jusqu'à lui
				if (*bas3 > bas)
					*bas3 = (uint8_t)bas;
				if (*haut3 == GRILLE_VIDE || *haut3 < haut)
					*haut3 = (uint8_t)haut;
				return;
			}
			if (*bas2 > bas) {
				if (*bas2 > haut) {   // entre le sol et le 2e : il devient le 2e, l'ancien 2e le 3e (l'ancien 3e est perdu)
					*bas3 = *bas2;
					*haut3 = *haut2;
					*bas2 = (uint8_t)bas;
					*haut2 = (uint8_t)haut;
					return;
				}
				*bas2 = (uint8_t)bas;
			}
			if (*haut2 >= haut)
				return;
			if (*bas3 <= haut) {   // rejoint le 3e
				if (*haut3 > haut)
					haut = *haut3;
				*bas3 = *haut3 = GRILLE_VIDE;
			}
			*haut2 = (uint8_t)haut;
			return;
		}
		if (*sol >= haut)
			return;
	}
	// le bloc du sol monte jusqu'à haut
	if (*bas2 > haut) {
		*sol = (uint8_t)haut;
		return;
	}
	if (*haut2 >= haut || *bas3 > haut) {   // rejoint le 2e (ou le recouvre) : le 3e devient le 2e
		*sol = *haut2 >= haut ? *haut2 : (uint8_t)haut;
		*bas2 = *bas3;
		*haut2 = *haut3;
		*bas3 = *haut3 = GRILLE_VIDE;
		return;
	}
	*sol = *haut3 > haut ? *haut3 : (uint8_t)haut;   // rejoint le 3e
	*bas2 = *haut2 = *bas3 = *haut3 = GRILLE_VIDE;
}

// Octet n (couche) de la case i : i peut dépasser la couche A (mêmes adresses que le jeu, GRILLE + i + n x 0x4000)
static inline uint8_t *grille_octet(ram8 *g, uint32_t i, uint32_t n) {
	return g && i < GRILLE_COUCHE ? &RAM_O8(g + i + n * GRILLE_COUCHE) : NULL;
}

static void grille_ajouter(ram8 *g, uint32_t i, uint32_t bas, uint32_t haut) {
	uint8_t k[5];
	for (uint32_t n = 0; n < 5; n++) {
		uint8_t *p = grille_octet(g, i, n);
		k[n] = p ? *p : (uint8_t)rd8(GRILLE + i + n * GRILLE_COUCHE);
	}
	case_ajouter(k, bas, haut);
	for (uint32_t n = 0; n < 5; n++) {
		uint8_t *p = grille_octet(g, i, n);
		if (p)
			*p = k[n];
		else
			wr8(GRILLE + i + n * GRILLE_COUCHE, k[n]);
	}
}

static void grille_construire(void) {
	ram8 *g = saturn_bloc(GRILLE, 5 * GRILLE_COUCHE);
	for (uint32_t i = 0; i < 5 * GRILLE_COUCHE; i += 4)
		if (g)
			RAM_E32A(g + i, 0xFFFFFFFFu);
		else
			wr32(GRILLE + i, 0xFFFFFFFFu);
	for (uint32_t e = DECOR;; e += DECOR_TAILLE) {
		const uint32_t etat = rd32(e + 8);
		if ((int32_t)etat < 0)
			break;
		uint32_t f = rd32(e + 0x14);
		if ((etat & 0x8000u) || (int32_t)f <= 0)
			continue;
		// case de départ : ligne x / 16 (le décalage perd le bit haut, comme dans le jeu), colonne z / 16, plus le décalage de la forme
		uint32_t origine = ((((uint32_t)rd16s(e) >> 4) << 8) >> 1) + ((uint32_t)rd16s(e + 4) >> 4) + rd16s(f);
		const uint32_t lignes = rd8s(f + 2), colonnes = rd8s(f + 3);
		f += 4;
		// paires décompressées dans FORMES (au moins une suite)
		int32_t reste = (int32_t)((lignes & 0xFFFFu) * (colonnes & 0xFFFFu));
		uint32_t w = FORMES;
		do {
			const int32_t n = (int32_t)rd8s(f++);
			const uint32_t paires = n >= 0 ? (uint32_t)n + 2 : (uint32_t)-n;
			for (uint32_t j = 0; j < paires; j++, w += 2) {
				const uint32_t s = n >= 0 ? f : f + 2 * j;
				wr8(w, rd8(s));
				wr8(w + 1, rd8(s + 1));
			}
			f += n >= 0 ? 2 : 2 * paires;
			reste -= (int32_t)paires;
		} while (reste > 0);
		const uint32_t hauteur = (uint32_t)rd16s(e + 2) >> 3;
		uint32_t r = FORMES, ligne = origine >> 7, l = lignes;
		do {
			ligne = (uint32_t)(int32_t)(int8_t)ligne;
			if ((int32_t)ligne < 0)
				break;
			uint32_t colonne = origine & 0x7Fu, i = origine, c = colonnes;
			do {
				uint32_t bas = rd8(r), haut = rd8(r + 1);
				r += 2;
				colonne = (uint32_t)(int32_t)(int8_t)colonne;
				if ((int32_t)colonne >= 0 && haut != 0xFFu) {
					bas += hauteur;
					haut += hauteur;
					if (bas < GRILLE_RETIRER && haut < GRILLE_RETIRER)
						grille_ajouter(g, i, bas, haut);
				}
				colonne++;
				i++;
			} while (--c);
			origine += 0x80;
			ligne++;
		} while (--l);
	}
	for (uint32_t i = 0; i < GRILLE_COUCHE; i++) {   // blocs du sol à retirer
		uint8_t k[5];
		for (uint32_t n = 0; n < 5; n++) {
			uint8_t *p = grille_octet(g, i, n);
			k[n] = p ? *p : (uint8_t)rd8(GRILLE + i + n * GRILLE_COUCHE);
		}
		if (k[0] != GRILLE_RETIRER)
			continue;
		const uint8_t nouveau[5] = {k[2], k[3], k[4], GRILLE_VIDE, GRILLE_VIDE};
		for (uint32_t n = 0; n < 5; n++) {
			uint8_t *p = grille_octet(g, i, n);
			if (p)
				*p = nouveau[n];
			else
				wr8(GRILLE + i + n * GRILLE_COUCHE, nouveau[n]);
		}
	}
}

static void drapeaux_construire(uint32_t salle) {
	const uint32_t listes = rd32(SALLE_LISTES);
	uint32_t s = listes + ((rd16s(listes + 6 * salle + 4) & 0xFFFFu) << 1), d = DRAPEAUX;
	int32_t reste = DRAPEAUX_TAILLE;
	ram8 *p = saturn_bloc(DRAPEAUX, DRAPEAUX_TAILLE + 0x84u);   // dernière suite comprise
	do {
		const int32_t n = (int32_t)rd8s(s++);
		const uint32_t octets = n >= 0 ? (uint32_t)n + 3 : (uint32_t)-n;
		for (uint32_t j = 0; j < octets; j++, d++) {
			const uint32_t v = rd8(n >= 0 ? s : s + j);
			if (p)
				RAM_O8(p + (d - DRAPEAUX)) = (uint8_t)v;
			else
				wr8(d, v);
		}
		s += n >= 0 ? 1 : octets;
		reste -= (int32_t)octets;
	} while (reste > 0);
}

// Lien de la salle : première fiche de 0x0602377E (6 octets : clé, a, b ; fin -1) de la clé *0x060FDD3E. Sa valeur est cherchée dans
// 0x06023650 (6 octets : marque, clé, valeur ; fin : marque négative) par cette clé, sinon par la salle *0x060FDD40. Trouvée :
// 0x060FE124 = a, 0x060FE126 = valeur, 0x060FE128 = b ; sinon 0x060FE126 = -1.
static bool lien_valeur(uint32_t cle, uint32_t *valeur) {
	for (uint32_t f = A(0x06023650u); (int32_t)rd16s(f) >= 0; f += 6)
		if (rd16s(f + 2) == cle) {
			*valeur = rd16s(f + 4);
			return true;
		}
	return false;
}

static void salle_lien(void) {
	const uint32_t cle = rd16s(0x060FDD3Eu);
	for (uint32_t f = A(0x0602377Eu);; f += 6) {
		const uint32_t c = rd16s(f);
		if (c == 0xFFFFFFFFu)
			break;
		if (c != cle)
			continue;
		uint32_t v;
		if (!lien_valeur(c, &v) && !lien_valeur(rd16s(0x060FDD40u), &v))
			break;
		wr16(0x060FE126u, v);
		wr16(0x060FE124u, rd16s(f + 2));
		wr16(0x060FE128u, rd16s(f + 4));
		return;
	}
	wr16(0x060FE126u, 0xFFFFu);
}

#if defined(ROUTINES_ESSAI)
// Pour la vérification seulement : 0x06017938 (vecteur 0x06003734, une caisse ou un bloc de glace a bougé) refait la grille comme
// les étapes 2 à 4 ; elle reste traduite dans le jeu (ses appelants rendent la main aussitôt : registres non suivis).
void grille_refaire(void) {
	grille_construire();
}
#endif

void salle_entrer(void) {
	const uint32_t salle = R[0];
	decor_construire(salle);
	grille_construire();
	drapeaux_construire(salle);
	salle_lien();
}
