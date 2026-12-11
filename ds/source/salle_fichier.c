// Salle faite au construire : chargement et empreinte (salle_fichier.h).
#include <stdio.h>
#include <string.h>
#include "salle_fichier.h"
#include "salle.h"
#include "saturn_rt.h"
#include "modules.h"

uint32_t salle_fichiers_lus, salle_fichiers_secours, salle_secours_cause[3], salle_secours_derniere;

static const ram8 zero_octet;
static const ram8 *octet_hi(uint32_t a) {   // comme hi() de salle_ram.c (RAM rangée selon OPTI_RAM_MOTS, saturn_ram.h)
	if (saturn_pretee(a)) {
		const ram8 *p = saturn_page_rendue(a);
		return p ? p : &zero_octet;
	}
	return SATURN_HI + (a - 0x06000000u);
}

// Par morceaux d'une page de 4 Ko (pages prêtées, saturn_rt.c) : une recherche d'adresse par page au lieu d'une par octet, même
// résultat (chargement de salle, écran noir : jusqu'à 62 Ko par salle).
uint32_t salle_fichier_empreinte(uint32_t h, const DsrPlage *p, uint32_t n) {
	for (uint32_t i = 0; i < n; i++) {
		uint32_t a = p[i].adresse, reste = p[i].longueur;
		while (reste) {
			if (a - 0x06000000u >= 0x100000u)
				return ~h;   // plage hors de la RAM haute : jamais égale
			uint32_t k = 0x1000u - (a & 0xFFFu);
			if (k > reste)
				k = reste;
			const ram8 *q = octet_hi(a);
			if (q == &zero_octet)   // page prêtée que le tas n'a pas pu rendre : lue comme des 0, comme avant
				for (uint32_t j = 0; j < k; j++)
					h *= 0x01000193u;
			else
				for (uint32_t j = 0; j < k; j++)
					h = (h ^ RAM_O8(q + j)) * 0x01000193u;   // suite des octets Saturn : empreinte du pak inchangée
			a += k;
			reste -= k;
		}
	}
	return h;
}

// --- nitro:/salles.pak (salle_fichier.h) : ouvert une fois, jamais fermé ---------------------------------------------------
#ifdef ZONE_HORS_DS
const char *salle_pak_chemin;
#endif
static FILE *pak;
static bool pak_essaye;
static uint32_t pak_cartes[PAK_FICHIERS];   // PakEnTete.carte

static FILE *pak_ouvrir(void) {
	if (!pak && !pak_essaye) {
		pak_essaye = true;
#ifdef ZONE_HORS_DS
		pak = salle_pak_chemin ? fopen(salle_pak_chemin, "rb") : NULL;
#else
		pak = fopen("nitro:/salles.pak", "rb");
#endif
		char m[4];
		if (pak && (fread(m, 4, 1, pak) != 1 || memcmp(m, PAK_MAGIE, 4) || fread(pak_cartes, sizeof(pak_cartes), 1, pak) != 1)) {
			fclose(pak);
			pak = NULL;
		}
	}
	return pak;
}

bool salle_pak_lire(void *d, uint32_t off, uint32_t n) {
	FILE *f = pak_ouvrir();
	return f && fseek(f, (long)off, SEEK_SET) == 0 && fread(d, 1, n, f) == n;
}

bool salle_pak_suite(void *d, uint32_t n) {
	return pak && fread(d, 1, n, pak) == n;
}

// Bloc de la carte en cours (PakCarte puis ses PakSalle) : relu quand la carte change.
static int carte_f = -1;
static PakCarte carte_c;
static PakSalle carte_s[PAK_SALLES_MAX];

#ifdef ZONE_HORS_DS
void salle_pak_oublier(void) {   // vérificateur : pak récrit (plans ajoutés) ; relu en entier
	if (pak)
		fclose(pak);
	pak = NULL;
	pak_essaye = false;
	carte_f = -1;
}
#endif

static bool pak_carte(int fichier) {
	if (fichier != carte_f) {
		carte_f = -1;
		if (fichier < 0 || fichier >= PAK_FICHIERS || !pak_ouvrir() || !pak_cartes[fichier]
		    || !salle_pak_lire(&carte_c, pak_cartes[fichier], sizeof(carte_c)) || carte_c.nb_salles > PAK_SALLES_MAX
		    || !salle_pak_lire(carte_s, pak_cartes[fichier] + sizeof(carte_c), sizeof(PakSalle) * carte_c.nb_salles))
			return false;
		carte_f = fichier;
	}
	return true;
}

static const PakSalle *pak_salle(int fichier, int salle) {
	return pak_carte(fichier) && salle >= 0 && salle < carte_c.nb_salles && carte_s[salle].dsr ? &carte_s[salle] : NULL;
}

uint32_t salle_pak_pixels(int fichier, int numero, bool demi) {
	uint32_t o = 0;
	const uint32_t idx = pak_carte(fichier) ? (demi ? carte_c.demi : carte_c.textures) : 0;
	if (idx && numero >= 0 && numero < PAK_TEXTURES && !salle_pak_lire(&o, idx + 4 * (uint32_t)numero, 4))
		o = 0;
	return o;
}

int salle_pak_plan(int fichier, int salle, uint16_t *liste, uint16_t *demi, int *nb_demi) {
	const PakSalle *s = pak_salle(fichier, salle);
	uint8_t n[2];
	if (!s || !s->plan || !salle_pak_lire(n, s->plan, 2) || n[0] < 1 || n[0] > PAK_GROUPE_MAX || n[1] > NB_TEXTURES_MAX
	    || !salle_pak_lire(liste, s->plan + 2, 2u * n[0]) || !salle_pak_lire(demi, s->plan + 2 + 2u * n[0], 2u * n[1]))
		return 0;
	*nb_demi = n[1];
	return n[0];
}

// Salle ouverte : la salle DSV2 en morceaux du pak (décor commun : quads du décor et fin de la salle pris dans la salle proprio).
typedef struct { uint32_t debut, fin, pak; } Morceau;   // octets [debut, fin) de la salle, au pak + (octet - debut)
static Morceau morceaux[4];
static int nb_morceaux;
static uint32_t dsr_taille;

void salle_fichier_fermer(void) {
	nb_morceaux = 0;
}

// DsrEnTete et plages (empreinte vérifiée si e) de la salle au pak o ; renvoie le début de sa salle DSV2 dans le pak, 0 : erreur.
static uint32_t dsr_lire(uint32_t o, DsrEnTete *e, bool verifier) {
	if (!salle_pak_lire(e, o, sizeof(*e)) || memcmp(e->magie, DSR_MAGIE, 4))
		return 0;
	if (verifier) {
		// plages compactées (salle_fichier.h, DSR3) lues par morceaux de 512 o, décodées par paquets de 64 plages
		uint32_t h = DSR_EMPREINTE_DEBUT, reste = e->octets_plages, a = o + sizeof(*e), n = 0, fin = 0, valeur = 0, decalage = 0;
		bool longueur = false;
		uint8_t b[512];
		DsrPlage p[64];   // 512 o de pile
		while (reste) {
			const uint32_t k = reste < sizeof b ? reste : sizeof b;
			if (!salle_pak_lire(b, a, k))
				return 0;
			for (uint32_t i = 0; i < k; i++) {
				valeur |= (uint32_t)(b[i] & 0x7F) << decalage;
				decalage += 7;
				if (b[i] & 0x80)
					continue;
				if (!longueur)
					p[n].adresse = fin + valeur;
				else {
					p[n].longueur = valeur;
					fin = p[n].adresse + valeur;
					if (++n == 64) {
						h = salle_fichier_empreinte(h, p, n);
						n = 0;
					}
				}
				longueur = !longueur;
				valeur = decalage = 0;
			}
			a += k;
			reste -= k;
		}
		if (n)
			h = salle_fichier_empreinte(h, p, n);
		if (h != e->empreinte)
			return 0;
	}
	return o + sizeof(*e) + e->octets_plages;
}

int salle_fichier_ouvrir(int fichier, int salle, DsrEnTete *e) {
	salle_fichier_fermer();
	const PakSalle *s = pak_salle(fichier, salle);
	if (!s)
		return SALLE_ABSENT;
	const uint8_t proprio = s->proprio;
	const uint32_t d = dsr_lire(s->dsr, e, true);
	if (!d)
		return SALLE_FORMAT;
	dsr_taille = e->taille;
	if (proprio == 0xFF) {
		morceaux[nb_morceaux++] = (Morceau){ 0, e->taille, d };
		return SALLE_OK;
	}
	// décor commun : [en-tête][quads du décor : proprio][quads des modèles ... sommets directs][entrées ... palettes : proprio]
	DsrEnTete ep;
	DsvEnTete h, hp;
	const PakSalle *sp = pak_salle(fichier, proprio);
	const uint32_t dp = sp ? dsr_lire(sp->dsr, &ep, false) : 0;
	if (!dp || !salle_pak_lire(&h, d, sizeof(h)) || !salle_pak_lire(&hp, dp, sizeof(hp)))
		return SALLE_FORMAT;
	const uint32_t q = h.off_quads + sizeof(DsvQuad) * h.nb_quads_decor;
	if (h.off_quads != sizeof(h) || hp.off_quads != sizeof(h) || hp.nb_quads_decor != h.nb_quads_decor || q > h.off_decor
	    || e->taille - h.off_decor != ep.taille - hp.off_decor)
		return SALLE_FORMAT;
	morceaux[0] = (Morceau){ 0, sizeof(h), d };
	morceaux[1] = (Morceau){ sizeof(h), q, dp + sizeof(h) };
	morceaux[2] = (Morceau){ q, h.off_decor, d + sizeof(h) };   // partie propre rangée juste après l'en-tête
	morceaux[3] = (Morceau){ h.off_decor, e->taille, dp + hp.off_decor };
	nb_morceaux = 4;
	return SALLE_OK;
}

bool salle_fichier_lire(uint8_t *d, uint32_t off, uint32_t n) {
	if (!nb_morceaux || off > dsr_taille || n > dsr_taille - off)
		return false;
	for (int i = 0; i < nb_morceaux && n; i++) {
		const Morceau *m = &morceaux[i];
		if (off >= m->fin || off < m->debut)
			continue;
		const uint32_t k = n < m->fin - off ? n : m->fin - off;
		if (!salle_pak_lire(d, m->pak + (off - m->debut), k))
			return false;
		d += k;
		off += k;
		n -= k;
	}
	return n == 0;
}

#ifdef SALLE_LUES
static uint8_t lues[0x100000 / 8];
static uint32_t lues_min = 0xFFFFFFFFu, lues_max;
void salle_lues_debut(void) {
	memset(lues, 0, sizeof(lues));
	lues_min = 0xFFFFFFFFu;
	lues_max = 0;
}
void salle_lue(uint32_t a, uint32_t n) {
	for (uint32_t k = 0; k < n; k++) {
		const uint32_t o = a + k - 0x06000000u;
		if (o >= 0x100000u)
			continue;
		lues[o >> 3] |= (uint8_t)(1 << (o & 7));
		if (o < lues_min) lues_min = o;
		if (o > lues_max) lues_max = o;
	}
}
int salle_lues_plages(DsrPlage *p, int max) {
	int n = 0;
	if (lues_min > lues_max)
		return 0;
	for (uint32_t o = lues_min; o <= lues_max; o++) {
		if (!(lues[o >> 3] & (1 << (o & 7))))
			continue;
		if (n && o == p[n - 1].adresse - 0x06000000u + p[n - 1].longueur) {   // contiguë : prolongée (jamais d'octet non lu)
			p[n - 1].longueur = o + 1 - (p[n - 1].adresse - 0x06000000u);
			continue;
		}
		if (n == max)
			return -1;
		p[n].adresse = 0x06000000u + o;
		p[n++].longueur = 1;
	}
	return n;
}
#endif
