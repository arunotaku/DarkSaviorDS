"""Génère ds/source/saturn_logique.c : la logique d'une image de jeu (joueur, déplacement, saut, collisions) traduite du code SH-2
du disque, et l'état de départ de la RAM (ds/nitrofiles/saturn/hi.bin et lo.bin).

Usage : python generer_saturn_c.py [disque.bin] [cibles_dynamiques.txt]

L'état de départ est celui d'une nouvelle partie, produit par le code d'initialisation du jeu exécuté sur les fichiers du
disque (outils/commun/init_jeu.py, « Dark Savior (USA) (Track 1).bin » par défaut) : aucune capture RAM.
Les fichiers produits contiennent du code et des données du jeu : ils ne sont pas versionnés (.gitignore).
"""
import os
import re
import sys

sys.path.insert(0, os.path.dirname(__file__))
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'commun'))
from sh2_traducteur import Capture, Traducteur
from init_jeu import DISQUE_DEFAUT, demarrage, ouvrir_disque
from adresses import A, A_ou_rien, adapter, adapter_module, FAMILLE

RACINE = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

# Plages traduites. Le reste (affichage VDP, son, internes de la fenêtre de texte...) : appel vide ou service DS (saturn_service).
PLAGES = [(0x06000000, 0x06080000),   # PROGRAM.002, 005, 115/108
          (0x0027A000, 0x00285D7C),   # PROGRAM.003 : routines natives des scripts d'acteurs (opcodes 0x5A/0x5B/0x83 : ramassages, messages...)
          (0x00296908, 0x00296B4C),   # PROGRAM.004 : enveloppes de la fenêtre de texte (internes 0x2943xx-0x294Bxx : dialogue.c)
          (0x0029FF6C, 0x002A0340),   # PROGRAM.004 : objets (donner 0x29FF6C/0x29FFD4, compter 0x29FFC8, retirer 0x29FFF8, équipement 0x2A0018-0x2A0254, points 0x2A0304)
          (0x002A52A0, 0x002A6300),   # PROGRAM.004 : automate des messages (0x2A5338 ouvrir, 0x2A5438 image, 0x2A5FEC interaction)
          (0x002A11E2, 0x002A120E),   # PROGRAM.004 : musique n (instruction 23xx des messages, 0x2A5850 jsr @r1) -> *0x290008 = 0x2900D0 ; ENTREES_SYSTEME
          (0x002929B4, 0x002929C8),   # PROGRAM.004 : registre VDP2 0x25F80108 = *0x2A71D0 (native 0x280B00) ; ENTREES_SYSTEME
          (0x00295AD8, 0x00295AE4),   # PROGRAM.004 : r0 = *0x2D0028 (natives 0x27E0F6, 0x285D18) ; ENTREES_SYSTEME
          (0x00295DCC, 0x00295DD8),   # PROGRAM.004 : r0 = *0x2D0024 (native 0x285AEE) ; ENTREES_SYSTEME
          (0x00290000, 0x00291410)]   # PROGRAM.006 : interface du son (boîte aux lettres du pilote 68000 en RAM son, son.c ; docs/son.md)

# PROGRAM.006 : table de 18 vecteurs en 0x00290000 (0x2900D0 musique, 0x290608 morceau court, 0x290BA0 mise en route...) par
# laquelle le jeu appelle le son (jsr @r0 après lecture du vecteur, appel dynamique : call_static). Cibles lues dans l'état de départ.
VECTEURS_SON = (0x00290000, 18)


def dans_plage(a):
    return any(d <= a < f for d, f in PLAGES)


# Changement de salle du jeu (fin de la boucle 0x0600CB88, PROGRAM.002, quand 0x060FDD44 != 0) ; aussi appelées par l'init 0x0600CAF8 et la reprise :
# 0x0600CEF8 entrée en salle (chargeur 0x0600DAFA, arrivée 0x0600D134...), 0x0600DAFA / 0x0600D134 et suivantes seules (état 4),
# 0x06012814 table de projection, 0x060124EA / 0x060124F6 demandes de fondu, 0x0600CF8E, 0x0600D7CE ; 0x0600DD1E : tâche du SH-2 esclave.
# Init du jeu 0x0600CAF8 jusqu'à la boucle d'image, traduite (s'arrête en BOUCLE_JEU, ARRETS) et lancée par saturn_rt.c (corps_jeu) ;
# 0x0600CAD0 : relance après une fin de Parallel (r0 = n), qui finit l'init par bra 0x0600CB3A. Routines qu'elles appellent :
# 0x0600D2EA : titre (PROGRAM.506 lu par 0x06002F90 r4 = 0x1FC : menu de slots DS, sauvegarde.c) puis arrivée (table 0x0600D684).
# 0x0600D2DC : même arrivée sans le titre (caches de carte oubliés 0x0600D4CE, puis bra 0x0600D372), appelée par 0x0600CAD0 après une
# fin de Parallel (natives 431 / 495 : jmp 0x0600C0C0) : relance de saturn_rt.c (corps_jeu), docs/chargeur_de_salle.md.
ENTREES_INIT = [0x0600CAF8, 0x0600CAD0, 0x0600D8C0, 0x0600D908, 0x0600DA76, 0x0600D2EA, 0x06017EF0, 0x0600D2DC]

ENTREES_SALLE = [0x0600CEF8, 0x0600DAFA, 0x0600DF0C, 0x0600D134, 0x06011118, 0x06011D64, 0x0600E150, 0x0601182C, 0x0600D7CE,
                 0x06012814, 0x060124EA, 0x060124F6, 0x0600CF8E, 0x0600DD1E]

# Partie de l'interruption de retour vertical (0x0600C830, IRQ 0x40, non exécutée sur DS) appelée par la ROM à chaque image d'écran :
# 0x0600C8B6 = pas du fondu demandé en 0x060FE176 (0x060124EA...), valeur 0x060FDD3C (0 = fini, bit 0x80 de 0x060FE176 posé).
# Les scripts attendent la fin du fondu (commande 0x83 0x6E, 0x00285198 : 0x060FDD3C == 0), ex. Jack sur le flanc du bateau (043_06).
INTERRUPTIONS = [0x0600C8B6]

# Vecteurs lus en RAM par ces routines (jsr @r0 après mov.l @r0,r0) : la cible est prise dans l'état de départ.
VECTEURS = [0x0600208C, 0x0600C090, 0x0600C11C, 0x06024000, 0x06024028, 0x06024030, 0x06024048,
            0x0027A004, 0x0027A008, 0x0027A00C, 0x0027A028, 0x0027A030,   # aiguillages des routines natives de PROGRAM.003 (0x0601AEF4...)
            0x0029208C, 0x00292034, 0x00292038, 0x00292074,               # messages : image, ouvrir n°, interaction, message système
            # opcode de script 0x9E (0x0601B3F0) : vecteur 0x06002088 = 0x06002244 (PROGRAM.001), l'objet se tourne et marche vers
            # Garian ; elle teste les 4 sens par les vecteurs 0x0600C0A0-0x0600C0AC (0x0601A1B8, 1CA, 1DC, 1EE). Non traduite avant :
            # appel vide, direction = 0x43 (octet bas de l'adresse - 1). docs/appels_systeme.md
            0x06002088, 0x0600C0A0, 0x0600C0A4, 0x0600C0A8, 0x0600C0AC]

# Routines remplacées par la DS (saturn_service, saturn_rt.c) : lecteur CD (PROGRAM.001), attentes d'interruption / de VDP,
# SH-2 esclave, DMA SCU. Elles ne sont pas traduites.
SERVICES = [0x06002EE8, 0x06002FD4, 0x06002F90, 0x060031B4, 0x0600309C, 0x06012606, 0x0601261A, 0x0601257C, 0x0601262E,
            0x0601263A, 0x06012666,
            0x06013E7A, 0x06017518, 0x060140F4, 0x060176C0,   # projection 3D des modèles pour la liste VDP1 : le GL de la DS projette (rendu.c)
            0x06011500, 0x060114FC,   # images des sprites (drapeau 0x40 de +0xA) décompressées puis copiées en VRAM VDP1 : sprites.c le fait
            0x060194B4,   # file des ombres 0x060E8F00 -> liste VDP1, puis file vidée : rendu.c dessine les ombres depuis la file
            0x0600DDDC,   # tri des commandes VDP1 par profondeur (fin de l'affichage 0x0600D962) : le GL de la DS trie lui-même (rendu.c)
            0x00296968,   # fermeture de la fenêtre de texte (vecteur 0x00292080) : effacement par dialogue.c
            0x06008D30,   # init SMPC des manettes (vecteur 0x06002064, titre) : attend deux interruptions (0x0600BE08) ; rien sur DS (titre.c)
            0x06008E0C,   # lecture SMPC des manettes (vecteur 0x06002068, interruption du titre) : pad DS en 0x0600BC50 (titre.c)
            0x0601E258,   # reprise de partie (0x0600CF8E) : rechargement du programme du jeu (module 0x06030000) : saturn_rt.c
            0x0600321C, 0x0600319C]   # piste audio du CD (vecteur 0x06002040) et état du lecteur (0x0600204C) : durée de la piste (saturn_rt.c)

# Routines réécrites à la main (ds/source/saturn_main.c, extra local) : vide, toutes remplacées par REMPLACEES ; le mécanisme reste
# (sans saturn_main.c, ou en mode public DS_PUBLIC=1, elles seraient traduites). Le travail propre à la DS est dans les accroches
# (ACCROCHES_ROUTINE : communes à toutes les versions ; ACCROCHES_DS : traduction seulement) et les services.
A_LA_MAIN = []
# Routines du jeu remplacées par notre code (ds/source/routines_ds.c, routines_ds.h ; public), écrit depuis ce qu'elles font : même
# RAM relue ensuite, registres relus par les appelants ; la traduction n'est pas émise. Vérifiées hors DS contre le code du jeu sur
# des captures (outils/diagnostic/verifier_routines.py). Ont remplacé A_LA_MAIN (saturn_main.c, extra local).
REMPLACEES = {
    0x060118BE: 'solide_dessous',   # acteur solide sous un objet (N x N : caisses, glace ; profil.py)
    0x06011938: 'solide_dessus',    # acteur solide au-dessus d'un objet
    0x002A4CC4: 'tampon_rectangle',   # PROGRAM.004 : rectangle du tampon des fenêtres, à chaque image (4,5 ms mesurés traduite)
    0x060125C8: 'copies_fin_image',   # file de copies de fin d'image : carte NBG0 des fenêtres vers le VDP2 en bloc (7 ms mesurés traduite)
    0x0601C052: 'portes_voisines',    # tables de portes : préchargement des salles voisines, à chaque image dans toutes les salles
    0x0601C05E: 'portes_table',       # une table de portes (r2)
    0x06018E1C: 'objets_afficher',    # affichage des objets : 244 projections du décor par l'aiguillage à chaque image (056_06)
    0x0600D7E4: 'textures_carte',     # carte neuve : échange de l'image des textures avec la VRAM VDP1, 65 024 tours (zéros sur DS)
    0x06012814: 'table_perspective',  # table de perspective à chaque changement de focale (zooms : 12,8 ms mesurés traduite en 034_02)
    0x0601786C: 'salle_entrer',       # entrée de salle : décor, grille de collision, drapeaux (157 ms traduite en 043_05, perf.txt)
}

# saturn_logique.c est compilé en PARTIES morceaux en parallèle (saturn_logique_0.c... : #define PARTIE n puis #include) ; compilé
# seul, il est vide. Les routines ne sont donc pas static (appels directs d'une partie à l'autre).
PARTIES = 8

# Code chargé pendant le jeu à une adresse vide dans l'état de départ (ex. 0x06030000 : fichier GFS 0x1F2 lu par 0x0601E258) :
# non traduisible depuis cet état, appel vide [à faire : modules de code].
MODULES = [0x06030000]

# Modules de code des salles : l'entrée en salle (0x0600DB1C) lit le fichier GFS 0x1B9 + k (PROGRAM.439 + k) en 0x00260000 par
# 0x06002F90, qui l'appelle (0x0600328E : jmp @r4). Ils remplissent le VDP2 de la salle (ciel, mer, île). Tous chargés à la même
# adresse : chacun est traduit dans son espace de noms (m<n>_<adresse>), call_static aiguille vers le module chargé
# (call_module, saturn_module_lu dans saturn_rt.c). Ajouter un n° ici suffit à traduire un autre module.
MODULE_BASE = 0x00260000
MODULES_SALLE = [440, 441, 442, 443, 444, 445, 446, 447, 448, 449, 497, 498, 499, 500, 501, 502, 503, 504]   # fonds de salle 440-449 (450-454 : jamais lus) ;
# combats : effets (500-504). n° de fond d'une salle = octet 2 & 0xF de la table 0x06020348 (+ 439) ; docs/modules_a_la_demande.md
# PROGRAM.500-504 (effets des combats, un par combat : lu en 0x260000 par 0x06024B04, n° = table 0x06024B24 indexée par le bit de
# 0x060FE77C ; combat de Bilan = 501 [vérifié : dump Ymir BILAN ATTAQUE SPECIAL]), appelés par 0x06024A08 / 0x06024A9E : 0x260000
# chargement d'un effet dans un slot, 0x260004 relogement de la table d'images (appelé seul : entrée). Même code dans les 5 fichiers,
# décalé : code jusqu'à la table (au-delà : données) ; LZSS vers la VRAM VDP1 = service DS (saturn_rt.c), qui note le flux pour
# sprites.c. [vérifié : même suite d'octets du LZSS, littéraux 0x26038C + décalage, table = LZSS + 0xF4] docs/fx_file.md
MODULE_FX_LZSS = {500: 0x002602BC, 501: 0x00260308, 502: 0x002601E4, 503: 0x002602F8, 504: 0x002602D0}
MODULE_FIN = {n: a + 0xF4 for n, a in MODULE_FX_LZSS.items()}   # 500 : 0x2603B0, 501 : 0x2603FC (table d'images)
MODULE_ENTREES = {n: [0x00260004] for n in MODULE_FX_LZSS}
MODULE_SERVICES = {n: (a,) for n, a in MODULE_FX_LZSS.items()}
# Feux d'artifice de PROGRAM.445 (fond de 011_06, 056_07) : services DS (saturn_rt.c). 0x261F74 copie le tampon de commandes vers
# la VRAM VDP1 à chaque image (ds/include/service_feux.h) ; 0x2617A4 (déplacement), 0x261190 (projection) et 0x26183C (carrés)
# des 256 étincelles d'un bouquet = notre code écrit depuis ce qu'elles font (ds/source/feux.c, feux.h) : même RAM relue
# ensuite, r8-r15 inchangés [vérifié hors DS contre le code du jeu : outils/diagnostic/verifier_feux.py].
MODULE_SERVICES[445] = (0x00261F74, 0x002617A4, 0x00261190, 0x0026183C)
# Roses de PROGRAM.497 : 0x261400 (appelée à chaque image par 0x29237A, *0x2FBA08) recopie les commandes VDP1 de son tampon
# 0x268304 dans la liste VDP1 ; service DS (saturn_rt.c) : note le tampon et le nombre de commandes pour rendu.c [vérifié hors DS
# contre le code du jeu : outils/diagnostic/verifier_roses.py].
MODULE_SERVICES[497] = (0x00261400,)
# PROGRAM.445 (fond de 011_06, 056_07) : interface des fonds appelée par 004 [vérifié, désassemblage 0x002932F4-0x0029337E] :
# 0x260004 / 0x260008 / 0x26000C (bra en tête du fichier) et *0x260010 / *0x260014 = listes d'étapes VDP2 posées par 0x002A3EE0
# (emplacements 0x002B8DF4) ; leurs routines, lues en mémoire par 0x002A3E34, ne sont atteintes par aucun appel statique.
MODULE_ENTREES[445] = [0x00260004, 0x00260008, 0x0026000C,
                       0x002613D8, 0x00261400, 0x00261428, 0x00261450, 0x00261478, 0x00261488]   # listes 0x2646B8, 0x2646F0
# PROGRAM.449 (030_07, 107_03) : autre forme de l'interface 004 [vérifié, désassemblage 0x00293154-0x002931C6] : 0x260004 et 0x260010
# appelés, *0x260008 = liste d'étapes 0x260C14 (posée par 0x002A3EE0), *0x26000C = 0x260494 rangé en *0x002FBA08 puis appelé par
# pointeur. 441, 443, 446-448 : seule entrée 0x260000 (aucun pointeur de code hors des littéraux, mesure des tables du fichier).
MODULE_ENTREES[449] = [0x00260004, 0x00260010, 0x00260494, 0x002609FC, 0x00260A78]
# PROGRAM.497 / 498 : lus en 0x260000 par les commandes NBG1 de 004 (0x293380, natives de script 0x27E0E4 n = 1 -> 0x29340C lit 497,
# 0x27C888 n = 2 -> 0x2934B0 lit 498, 0x27C8F4 / 0x27CF48 / 0x27CF5A n = 3 / 4 / 5) [vérifié : désassemblage 0x293380-0x2935BA, dump
# ROSECOMBATGRACON : 497 en 0x260000]. Têtes : *0x260004 / *0x260008 = listes d'étapes VDP2 (0x2A3EE0) ; dans 497, *0x260008 =
# 0x261400 rangé en *0x2FBA08 (commandes VDP1 des roses, appelé par 0x29237A). Routines des listes (0x26388C ; 498 : 0x260EDC,
# 0x260F04) atteintes seulement par pointeur.
MODULE_ENTREES[497] = [0x00261400, 0x00261860, 0x00261898]
# PROGRAM.499 : lu en 0x260000 par la native 296 (0x0027CE14, script 355 : cabaret 036_04 / 036_11, 069_09) [vérifié : désassemblage].
# Même forme que 497 / 498 : *0x260004 = 0x260300, *0x260008 = 0x260328 = listes d'étapes VDP2 (paires étape / application, fin 0) ;
# leurs routines (cartes VDP2 en 0x25E7E000 par 0x260020) ne sont atteintes que par pointeur.
MODULE_ENTREES[499] = [0x00260150, 0x00260160, 0x00260188, 0x002601B0, 0x002601D8, 0x002601F8]
MODULE_ENTREES[498] = [0x0026016C, 0x0026017C, 0x0026020C, 0x0026022C, 0x00260278, 0x00260288, 0x002602D0, 0x002602D6]
# Routines de module réécrites à la main dans ds/include/module_<n>.h (inclus par m<n>.c), à la place du code traduit (extras
# locaux, jamais publiés). Aucune : les feux de 445 et les roses de 497 sont des services DS publics (MODULE_SERVICES).
MODULE_A_LA_MAIN = {}
# Accroches DS autour d'une routine de module traduite (pas de VDP1 sur DS : le rendu dessine les commandes depuis la RAM, rendu.c ;
# images des sprites pour sprites.c) : {(module, adresse): (avant, après)}. Les versions à la main (module_<n>.h) font de même en
# place, d'où : seulement quand la routine est traduite (version publique, ou extra absent).
MODULE_ACCROCHES = {
    # 497 : 0x261808 décompresse l'image des roses (flux *0x2656AC, *0x2656A0 octets) en VRAM VDP1 0x68000, palette en 0x6F000
    # (*0x26569C couleurs de *0x2656A8) et 31 paliers plus sombres : notés pour sprites.c
    (497, 0x00261808): ('sprites_fx_slot(0, 497, 0x25C68000u, rd32(0x002656ACu), rd32(0x002656A0u), 0x25C6F000u, rd32(0x002656A8u), '
                        '2 * rd32(0x0026569Cu), 32);', ''),
}
MODULE_ACCROCHES_DECL = ['extern uint32_t rendu_vdp1_src, rendu_vdp1_nb;   // rendu.c',
                         'void sprites_fx_slot(int slot, uint32_t module, uint32_t vram, uint32_t flux, uint32_t taille, uint32_t pal_vram,',
                         '                     uint32_t pal_ram, uint32_t pal_octets, uint32_t paliers);   // sprites.c']
# Règle du générateur « routines chaudes » (optimisation feux d'artifice) : routines de module traduites qui tournent des milliers
# de fois par image, réécrites par trois traitements du texte traduit, sans rien changer à ce que fait le code :
# 1. registres locaux : r0-r14 du SH-2 sont des variables locales du C (rgN) au lieu du tableau global R[]. Sinon chaque
#    instruction relit et réécrit R[] en mémoire ; ici gcc les garde dans les registres de l'ARM. R[] est remis à jour avant chaque
#    appel (registres que l'appelé peut lire) et chaque sortie (registres modifiés), relu après un appel (registres que l'appelé
#    peut modifier) : à chaque appel et en sortie, R[] a les mêmes valeurs que dans le code traduit habituel. r15 (pile) reste
#    dans R[] : une interruption du jeu lancée par un accès au matériel (fin d'un DMA du SCU, titre.c) prend la pile en R[15] et
#    rend tous les registres. Les rd* / wr* ne lisent ni n'écrivent R[] (saturn_rt.c).
# 2. accès en ligne : rd* / wr* / mac_l -> versions de ds/include/acces_en_ligne.h (pile et zone du module lues et écrites sans
#    appel de fonction ; mêmes octets).
# 3. appel calculé (jsr @Rn, CALL_DYN) vers une routine du module dont l'adresse est une constante de la routine : appel direct
#    si la cible est celle-là (même routine que call_static, qui la cherchait dans la table du module), sinon call_static.
# Forme non prévue (ATTENTE, appel hors d'une ligne à lui seul) : routine laissée telle quelle, avec un message.
# Aucune pour l'instant : les routines des feux d'artifice de 445 qui l'ont fait écrire (déplacement, projection et carrés des
# 256 étincelles d'un bouquet ; 52 000 instructions SH-2, 1 792 appels et 2 048 accès au diviseur par bouquet et par image) sont
# devenues des services DS (MODULE_SERVICES, ds/source/feux.c).
MODULE_ROUTINES_CHAUDES = {}
REG_LOCAL = re.compile(r'\bR\[(\d+)\]')
REG_ECRIT = re.compile(r'\bR\[(\d+)\] = ')
APPEL = re.compile(r'^\t(CALL\w*)\((.*)\);$')
ACCES = re.compile(r'(?<![\w.])(rd8s|rd8|rd16s|rd32|wr8|wr16|wr32|mac_l)\(')


def effets_appel(n, ligne, textes, vus=()):
    """Registres (0-14) que l'appel de la ligne peut lire et modifier : (lus, écrits). Routine du module traduite : ceux de son
    texte et de ses appels, de proche en proche ; tout autre appel (jeu, call_static, service, routine à la main ou accrochée,
    saut calculé) : tous."""
    tous = (set(range(15)), set(range(15)))
    m = APPEL.match(ligne)
    if not m or m.group(1) != 'CALL_F':
        return tous
    cible = re.fullmatch(r'0x([0-9A-F]{8})U, m(\d{3})_([0-9A-F]{8})', m.group(2))
    if not cible or int(cible.group(2)) != n:
        return tous
    a = int(cible.group(3), 16)
    texte = textes.get((n, a), '')
    if (a in vus or 'void m%03d_%08X(void) {' % (n, a) not in texte or (n, a) in MODULE_ACCROCHES
            or any(x in texte for x in ('SAUT_DYN(', 'ATTENTE(', 'CALL(', 'CALL_DYN(', 'CALL_SYSTEME', 'CALL_FS('))):
        return tous
    lus = {int(k) for k in REG_LOCAL.findall(texte)} - {15}
    ecrits = {int(k) for k in REG_ECRIT.findall(texte)} - {15}
    for l in texte.split('\n'):
        if APPEL.match(l):
            l2, e2 = effets_appel(n, l, textes, vus + (a,))
            lus |= l2
            ecrits |= e2
    return lus, ecrits


def routine_chaude(n, a, textes):
    """Texte de la routine (n, a) réécrit (MODULE_ROUTINES_CHAUDES) ; None si une forme n'est pas prévue."""
    texte = textes[(n, a)]
    entete = 'void m%03d_%08X(void) {' % (n, a)
    lignes = texte.split('\n')
    if lignes[0] != entete or lignes[-1] != '}' or texte.count(entete) != 1:
        return None
    corps = lignes[1:-1]
    for l in corps:
        if 'ATTENTE(' in l or ('CALL' in l and not APPEL.match(l)) or ('return;' in l and l.strip() not in ('return;', 'SAUT_DYN(TGT); return;')):
            return None
        if re.search(r'\bR\b(?!\[\d+\])', l):   # R sans indice fixe
            return None
    utilises = sorted({int(k) for l in corps for k in REG_LOCAL.findall(l)} - {15})
    ecrits = sorted({int(k) for l in corps for k in REG_ECRIT.findall(l)} - {15})
    # cibles possibles d'un appel calculé : constantes de la routine qui sont des routines traduites du module
    cibles = sorted({int(v) for l in corps for v in re.findall(r'\bR\[\d+\] = (\d+);', l)
                     if 'void m%03d_%08X(void) {' % (n, int(v)) in textes.get((n, int(v)), '')})
    local = lambda l: ACCES.sub(lambda m: m.group(1) + '_en_ligne(',
                                REG_LOCAL.sub(lambda m: 'R[15]' if m.group(1) == '15' else 'rg' + m.group(1), l))
    ranger = lambda regs: ''.join('R[%d] = rg%d; ' % (k, k) for k in regs)
    relire = lambda regs: ''.join(' rg%d = R[%d];' % (k, k) for k in regs)

    def appel(ligne):   # ligne d'appel (texte d'origine) -> rangement, appel, relecture
        lus, mod = effets_appel(n, ligne, textes)
        return ranger(sorted(set(ecrits) & lus)) + local(ligne).strip() + relire(sorted(set(utilises) & mod))
    sortie = [entete]
    if utilises:
        sortie.append('\tuint32_t ' + ', '.join('rg%d = R[%d]' % (k, k) for k in utilises) + ';   // registres locaux (générateur)')
    for l in corps:
        if l.strip() == 'CALL_DYN(TGT);' and cibles:
            directs = ['if (TGT == 0x%08XU) { %s }' % (c, appel('\tCALL_F(0x%08XU, m%03d_%08X);' % (c, n, c))) for c in cibles]
            sortie.append('\t' + ' else '.join(directs + ['{ %s }' % appel(l)]))
        elif APPEL.match(l):
            sortie.append('\t' + appel(l))
        elif l.strip() in ('return;', 'SAUT_DYN(TGT); return;'):
            sortie.append('\t' + ranger(ecrits) + local(l).strip())
        else:
            sortie.append(local(l))
    sortie.append('\t' + ranger(ecrits).rstrip())   # fin sans return (jamais : chaque bloc finit par un saut ou un return)
    sortie.append('}')
    resultat = '\n'.join(sortie)
    reste = re.sub(r'R\[(\d+)\] = rg\1;|rg(\d+) = R\[\2\][;,]', '', resultat)   # sans les rangements / relectures
    assert not re.search(r'\bR\[(?!15\])\d+\]', reste), 'routines chaudes : R[] restant dans %08X' % a
    return resultat

# Extras locaux (code du jeu réécrit à la main, jamais publié) : pris s'ils sont là, hors mode public.
PUBLIC = os.environ.get('DS_PUBLIC') == '1'
if PUBLIC or not os.path.isfile(os.path.join(RACINE, 'ds', 'source', 'saturn_main.c')):
    A_LA_MAIN = []
MODULE_A_LA_MAIN = {n: v for n, v in MODULE_A_LA_MAIN.items()
                    if not PUBLIC and os.path.isfile(os.path.join(RACINE, 'ds', 'include', 'module_%d.h' % n))}

# Écran titre PROGRAM.506, lu en 0x06030000 par 0x0600D342 (service 0x06002F90, r4 = 0x1FC) et appelé : traduit comme les modules
# de salle (m506_<adresse>). Ses menus appellent PROGRAM.004 : les routines du carnet y sont exécutées (saturn_titre_actif) sans
# ouvrir le carnet sur l'écran du bas. Le code s'arrête en 0x06036610 (au-delà :
# variables et données ; des adresses de données passées en argument seraient prises pour des routines). docs/titre.md
MODULE_TITRE = 506
TITRE_BASE, TITRE_FIN_CODE = 0x06030000, 0x06036610
TITRE_SAUTS_INTERNES = {
    # boucle du titre 0x06030342 : aiguillage de l'état 0x06036630 (12 états, table relative 0x06030484) puis retour en 0x06030342
    0x06030480: [0x0603049C, 0x060304A2, 0x060304B4, 0x060304C6, 0x060304A8, 0x060304BA, 0x060304CC, 0x060304D2, 0x060304AE,
                 0x060304C0, 0x060304D8, 0x06030536],
    # copie déroulée 0x06036114 (16 mots longs par tour) : fin du reste par saut dans la suite de copies (r6 = -16..0)
    0x060360BC: [0x06036104 + 4 * k for k in range(-16, 1)],
}
# Boucles d'attente du titre (variables posées par ses interruptions, titre.c) : une image DS par tour.
# 0x06030514 : drapeau 0x06036658 (retour vertical / fin de dessin VDP1) ; 0x06031594 : compteur d'images 0x06036648.
TITRE_ATTENTES = [0x06030514, 0x06031594]
# Attente de la fin du DMA précédent (0x0605556C, effacé par l'interruption de fin de DMA) : une image seulement si le DMA attend
# encore son déclencheur (début du retour vertical).
TITRE_ATTENTES_RETOUR = [0x0603633A, 0x060363BC]
# Routines du titre remplacées par la DS (titre.c) : 0x06031C90, copie de la liste VDP1 (pas de carrousel 3D sur DS, choix d'Aru).
# Les états 1 et 2 (menu des sauvegardes du jeu) sont traduits.
# 0x060316C8 : calcul du carrousel 3D à chaque tour (matrices, liste VDP1 en RAM ; aucune écriture VDP2 [vérifié : m506.c]) : vide.
# 0x0603076C : fondu d'entrée du menu (titre.c : valeurs finales tout de suite). 0x06030F38 : « Are you sure » de l'effacement
# (titre.c : effacement sans confirmation, choix d'Aru).
# 0x06033244 : boutons Begin / Erase du menu (titre.c : trois boutons Load / Begin / Erase, demande d'Aru).
# 0x060305F8 : sortie vers le jeu (titre.c : chargement, ou partie neuve sans slot pour le bouton Begin de la DS).
TITRE_SERVICES = [0x06031C90, 0x060316C8, 0x0603076C, 0x06030F38, 0x06033244, 0x060305F8]
# Routines du titre atteintes seulement par un pointeur rangé dans ses données (le traducteur ne les voit pas) : 0x0603076C =
# tâche du fondu d'entrée (pointeur en 0x0603665C, inscrite par 0x060353D4, appelée par 0x0603540C) : décalage de couleur
# 0x0606BBE8 de -256 à 0 et mosaïque 0x0606BBC8, recopiés à chaque image par 0x0603142C. Sans elle : sol et logos noirs.
# 0x0603076C est maintenant remplacée par la DS (TITRE_SERVICES, titre.c) : pas de fondu du menu sur DS (choix d'Aru).
# 0x06030082 (slot occupé ?) et 0x060300F0 (effacement du slot) : appelées par la DS à la place de la confirmation 0x06030F38.
# 0x06032A10 (cadre), 0x06032D80 (texte n à une place), 0x06032AC4 (carte NBG0 vers la VRAM), 0x06030062 / 0x060300D4 /
# 0x06030128 / 0x06030120 (relais de 0x060305F8) : appelées par titre.c à la place de 0x06033244 et 0x060305F8.
TITRE_ENTREES = [0x06030082, 0x060300F0, 0x06032A10, 0x06032D80, 0x06032AC4, 0x06030062, 0x060300D4, 0x06030128, 0x06030120]
# Générique PROGRAM.505, lu en 0x06090000 par la native 0x0027D916 et appelé par la native 0x0027DB28 : programme autonome (init,
# boucle d'images 0x06090344 qui ne rend la main qu'à la fin), traduit comme le titre (m505_<adresse>, même zone). Le code s'arrête
# en 0x06093DB0 (au-delà : textes, polices, variables). Attente d'image : 0x0609068C boucle en 0x060906C2 sur le compteur 0x06093ED4
# posé par l'interruption 0x40. Pilote SMPC de la manette remplacé par la DS (titre.c) : 0x060922CC (init) et 0x060923A8 (mise à
# jour : mot manette de la table 0x060AD930, ~(octet0 << 8 | octet1) comme titre.c). docs/credits.md
MODULE_CREDITS = 505
CREDITS_BASE, CREDITS_FIN_CODE = 0x06090000, 0x06093DB0
CREDITS_ATTENTES = [0x060906C2]
CREDITS_SERVICES = [0x060922CC, 0x060923A8]
# Routines des objets de fondu (appelées par pointeur : 0x06093BD4 = jmp @r5, objets de la liste 0x060AD7D0) : sept pointeurs rangés
# dans les tables de données du fichier, hors de tout littéral du code [vérifié : balayage de PROGRAM.505] ; décalage de couleur
# 0x25F80110-0x25F8011A. Sans elles : appel vide, aucun fondu du ciel.
CREDITS_ENTREES = [0x0609138C, 0x060913BC, 0x060913E8, 0x060913FC, 0x06091444, 0x06091458, 0x060914C0]
# Cibles des relais de PROGRAM.505 (0x06090044-0x0609007C) : traduites avec le jeu.
VECTEURS_CREDITS = [0x06002040, 0x0600204C, 0x06002060, 0x06002064, 0x0600C0C8, 0x00290044, 0x00290004, 0x0600C018, 0x002920E8,
                    0x00290000]   # pas 0x0600203C (relais 0x0609002C jamais appelé : 138 routines GFS, 40 Ko de RAM)

# Vecteurs lus par les relais de PROGRAM.506 (0x06030032-0x06030130) : leurs cibles doivent être traduites (jeu et PROGRAM.004).
VECTEURS_TITRE_506 = [0x06002044, 0x06002064, 0x06002068, 0x0600206C, 0x06002074,
                  0x00292008, 0x00292030, 0x0029209C, 0x002920A0, 0x002920A4, 0x002920A8, 0x002920AC, 0x002920B0, 0x002920B4,
                  0x002920B8, 0x002920C0, 0x002920C4, 0x002920C8, 0x002920CC, 0x002920D8, 0x002920E4, 0x002920F8, 0x002920FC]
VECTEURS_TITRE = VECTEURS_TITRE_506 + VECTEURS_CREDITS

# Partie VDP2 du tick du système (0x002922CC, vecteur *0x00292000, appelé par le jeu à l'entrée en salle avec r4 = 0 et à chaque
# image avec r4 = -1) : 0x00292858 (r4 = 0 : registres et tables VDP2 de la salle ; toujours : 0x00292624). Le reste du tick
# (fenêtres, messages) est rendu par la DS (dialogue.c). Traduites avec le système, exécutées en mode carnet (saturn_rt.c).
SYSTEME_JEU = [0x00292858]

# Système de fenêtres hors carnet (ds/source/fenetres.c, FENETRES_JEU) : routines atteintes seulement par les vecteurs de
# PROGRAM.004 depuis le jeu ou PROGRAM.003, jamais depuis le carnet : traduites avec le système. 0x295B80 (*0x29204C, titrage n°) ;
# barre de vie : 0x295758 (*0x292058, montrer, 0x0601BE1A), 0x2957BC (*0x29205C, redessiner), 0x29567C (*0x292060, valeurs),
# 0x2957E4 (*0x292084, cacher, 0x0601BE3E). Le gestionnaire 0x293B34 et la composition 0x2942B8 le sont déjà (carnet).
# docs/fenetres.md
FENETRES_JEU = [0x00295B80, 0x00295758, 0x002957BC, 0x0029567C, 0x002957E4]

# Tables de sauts du jeu dont les cibles sont atteintes par appel dynamique : (adresse, nombre maximal d'entrées).
# 0x06019A2C : handlers des opcodes de script d'acteur (appelés par 0x06019A1C). Un handler non traduit ne dépile pas PR :
# la pile se décale, la boucle des objets ne s'arrête plus et écrase la RAM (plantage de 010_02).
TABLES_SAUTS = [(0x06019A2C, 256),
                # PROGRAM.003 : routines natives n° (opcodes 0x5A/0x5B : < 500, 500-865 (au-delà : données), 900-999, 1000-1199 ; 0x83 : 0x0027A008)
                (0x0027A048, 500), (0x0027E410, 366), (0x00281B28, 100), (0x00282594, 200), (0x00284174, 256),
                # combat, 2e aiguillage 0x060276DC (appelé par 0x06025B34 pour chaque combattant) : si l'état de l'autre (octet
                # 0x2FB040 / 0x2FB080) vaut 38 ou 77, saut par l'état de l'effet (*r1 = 0, 4, ... 20) dans cette table : 0x06027710 /
                # 0x060277FC / 0x0602788A créent 2 effets (0x06025EF2), 0x06027742 / 0x060278BC les rapprochent du combattant,
                # 0x06027832 les fait monter puis s'arrêter. Non traduites avant : appels vides (perf.txt d'Aru, 073_00, Musashi).
                (0x060276F8, 6)]

# Tables de sauts à décalages 16 bits signés depuis leur début (mova + mov.w @(r0,r1) + jmp) : (adresse, nombre d'entrées).
# 0x002A58A8 : commandes 0x2Fxx des messages (0x2A5884, 45 commandes).
# IA de l'ennemi en combat (PROGRAM.005, 0x06024B3A, appelée par 0x060240C2) : choix d'action 0x06024C6E (4), 0x06024D44 (6),
# 0x06024EB0 (4), 0x06024FCC (4) (jmp @r0) et commandes d'IA 0x060256E8 (18, jsr @r9 depuis 0x060256AA). Non traduites avant
# : appels vides, l'ennemi n'envoyait aucune touche (0x060FDCF9). docs/combats.md
# 0x00297000 : dessin des pages F0xx de l'enfant 0x2D026C (0x296FCC, indice = page - 0xF001, 0xA5 entrées) : récap F041-F044,
# WINNER de défaite F051/F052, F061, F08x, F09x, F0Ax. Non traduites avant : pages calculées mais carte NBG0 vide
# [vérifié : capture DS ds_VICTOIRE + exécution du code Saturn sur cette capture]. docs/combats.md
# 0x06027A18 : images rémanentes de Garian (automate 0x2FB11C, 0x060279F0 jsr @r3, 4 états) ; les étapes suivantes, rangées en
# +0x18 (0x06027B0C, B48, BA2, BD2), sont dans cibles_dynamiques.txt. docs/fx_file.md
# 0x06025C3C : automates d'effets des combattants (PROGRAM.005), aiguillés chaque image par 0x06025C1C (octet d'état 0x2FB608
# Garian / 0x2FB808 ennemi, jsr @r7) : 134 états, 104 gestionnaires 0x06025D48-0x06026FE6. Avant, 6 seulement
# (cibles_dynamiques.txt) : un effet d'état non traduit bloquait l'automate du combattant. docs/ram.md
# 0x060250D0 : tremblement de la caméra en combat (vecteur 0x06024094 = 0x060250B8, état 0x2FBA0C par pas de 2) : 0x060250DC rien,
# 0x060250E0 / 0x060250E6 sinus amorti sur 24 images ajouté à la cible y 0x060FDD4E, 0x06025138 cible + 4. Non traduites avant :
# 0x060250DC vu 1916 fois en appel vide (perf.txt d'Aru, 019_05), aucun tremblement. docs/combats.md
TABLES_RELATIVES = [(0x002A58A8, 45),
                    (0x06024C6E, 4), (0x06024D44, 6), (0x06024EB0, 4), (0x06024FCC, 4), (0x060256E8, 18),
                    (0x00297000, 0xA5), (0x06027A18, 4), (0x06025C3C, 134), (0x060250D0, 6)]

# Tables de paires (n° long, routine longue), fin 0xFFFFFFFF, parcourues puis atteintes par `jmp @r0` : (adresse, nombre maximal).
# 0x06028E98 : utilisation d'un objet du carnet (0x2A1034 -> *0x06024020 = 0x06028E7C, saut en 0x06029020). docs/objets.md
TABLES_PAIRES = [(0x06028E98, 64)]

# Scripts d'effets VDP2 de PROGRAM.004 : paires (étape, application) terminées par (0, 0), posées par 0x2A3EE0, exécutées par
# 0x2A3E34 (étape) et 0x2A3E64 (application) via 0x2A67D4 (jmp @r5) : cibles lues dans les données, que le traducteur ne voyait pas
# (appels vides, éclairs du prologue absents). 0x2930BC (scène 3) : 0x2A7040/0x2A70E0 éclairs (COA), 0x2A7090/0x2A7100 ;
# 0x29342C : 0x2A712C. Les scripts fournis par un module de salle (*0x260008, *0x260010...) ne sont pas couverts ici.
SCRIPTS_EFFETS = [0x002A7040, 0x002A7090, 0x002A70E0, 0x002A7100, 0x002A712C]


# Carnet (touche X de la manette Saturn, bit 0x40 : 0x0600F484 -> 0x0600F42C -> vecteur 0x00292014) : écrans du « système »
# PROGRAM.004 traduits à part, à partir de l'automate 0x002A0E50, avec tout ce qu'il appelle. Ces routines ne s'exécutent que
# carnet ouvert (saturn_systeme_actif, saturn_rt.c) : ailleurs, un appel du reste du jeu vers l'une d'elles reste ce qu'il était
# (appel vide ou service DS, ex. dialogue.c pour la fenêtre de texte).
CARNET = 0x002A0E50
FIN_CARNET = 0x002A1034   # utiliser un objet : carnet déjà fermé (voir plus bas)
PLAGE_SYSTEME = (0x00292000, 0x002A7100)   # code de PROGRAM.004
# Toujours rendus par la DS, même carnet ouvert : décalage de la bibliothèque C (saut calculé dans une table d'octets), attente
# de lecture CD, banque de messages, fichier PROGRAM.510 / 511 en 0x2DB004 ou 0 (0x29F738, docs/appels_systeme.md) (saturn_rt.c,
# dialogue.c).
SERVICES_SYSTEME = [0x002A67D8, 0x002A1060, 0x0029F6D4, 0x0029F70C, 0x0029F738,
                    0x00295858, 0x002958D8]   # légende des fresques : morceau PROGRAM.514 / 515 lu en 0x2B9000 (saturn_rt.c)
# Appels du reste du jeu qui ouvrent un écran du système : exécutés en mode carnet (CALL_SYSTEME, saturn_rt.h).
# Commande de script 0x14 (oiseau noir, Yes : automate 0x2A5C86) : écran 0xA600 (choix du slot, 0x299C58) puis sa boucle 0x294164.
# Liste (adresse de retour, cible). docs/sauvegarde.md
ECRANS_SCRIPT = [(0x002A5C94, 0x0029DAE0), (0x002A5C9A, 0x00294164),
                 (0x0600CFA4, 0x002A0A88),   # reprise de partie (0x0600CF8E) : recharger le slot courant (vecteur 0x2920D4)
                 # init du jeu 0x0600CAF8 : fenêtres du système (vecteur 0x292008) et 0x292438 (vecteur 0x292018)
                 (0x0600CB24, 0x002938D6), (0x0600CB34, 0x00292438)]
# Accroches de la DS dans le code traduit : (routine, étiquette, code C inséré juste après l'étiquette). Sauvegarde instantanée
# (option de decompilation/outils/cheats.xml, sauvegarde.c, docs/sauvegarde.md « Sauvegarde instantanée ») :
ACCROCHES_DS = [
    # générique 505 (native 0x0027DB28 : CALL 0x06090000) : BIOS et interruptions du module avant, écrans après (titre.c)
    (0x0027DB28, 'L_0027DB28', 'credits_debut();'),
    (0x0027DB28, 'L_0027DB30', 'credits_fin();'),
    # manette de Garian : porte du carnet passée (0x060FDCF2 == 0), juste avant le test de X ; R demandé -> écran des slots, puis
    # rts comme 0x0600F42C (pile équilibrée en 0x0600F508)
    (0x0600F484, 'L_0600F510', 'if (sauvegarde_instantanee_porte()) { sauvegarde_instantanee_ouvrir(); return; }'),
    # sauver le slot r4 : marque du slot avant la somme et l'écriture du fichier (0x2A0754)
    (0x002A0ADC, 'L_002A0ADC', 'sauvegarde_instantanee_slot(R[4]);'),
    # 3 slots : après le nom du lieu (0x29ED38) du slot r10, fenêtre r9 ; r0-r7 libres ensuite
    (0x0029D974, 'L_0029DA48', 'sauvegarde_instantanee_lieu(R[9], R[10]);'),
    # superSaut (option de decompilation/outils/cheats.xml, main.c, docs/debug.md « Triches ») : saut de Garian = 0x060108EC (départ, +0x5C = 2),
    # 0x060109CE (montée : table de mots 0x06010B08, +0x5C avance de 2 par image), 0x06010BB4 (chute) [vérifié : traceur.py sur la
    # capture SAUT SUR PLACE]. L + saut tenus : +0x5C n'avance plus dès le premier pas non nul (r2 ; l'arc commence par 0 0) : même
    # pas à chaque image (12, montée linéaire) ; relâché : fin de l'arc puis chute. Plafond (0x0601187C) ignoré pendant ce temps
    # (choix d'Aru : pas de plafond). En chute (r0 = +0x5C négatif : 0x8000 + pas) : +0x5C = 6 (1er pas non nul, 12), montée à
    # l'image suivante. Les deux vérifiés en rejouant la capture avec ces accroches (traceur.py)
    (0x060109CE, 'L_060109E2', 'if (triche_saut && GBR == 0x060DEF00u && R[2]) R[0] = sub(R[0], 2);'),
    (0x060109CE, 'L_060109FA', 'if (triche_saut && GBR == 0x060DEF00u) R[7] = 0xFFFFFFFFu;'),
    (0x06010BB4, 'L_06010BE0', 'if (triche_saut && GBR == 0x060DEF00u && (int32_t)R[0] < 0) { wr16(GBR + 92u, 6); goto L_06010D14; }'),
    # modeClip (idem) : L tenu, une case du bord avant de Garian (0x06012168, appelée 8 fois par 0x06011F2C, 0x06011FB4, 0x0601203A,
    # 0x060120D0) ne bloque que sans sol (0xFF) ou avec le drapeau 0x80 ; acteurs solides (0x060117B2) ignorés dans la manette
    (0x06012168, 'L_06012168', 'if (triche_clip && GBR == 0x060DEF00u) { mode_clip_case(); return; }'),
    (0x0600F484, 'L_0600F85A', 'if (triche_clip) T = 1;'),
    (0x0600F484, 'L_0600FA26', 'if (triche_clip) T = 1;'),
    (0x0600F484, 'L_0600FBC4', 'if (triche_clip) T = 1;'),
    (0x0600F484, 'L_0600FDA4', 'if (triche_clip) T = 1;'),
    # wagonnet (idem) : 0x0601CA48 = pas du wagonnet de la mine (vecteur 0x0600C124, GBR = wagonnet) ; Y appuyé -> chemin de rails
    # avancé jusqu'à son 0xFF : passage à la salle suivante du jeu à cette image (main.c wagonnet_fin)
    (0x0601CA48, 'L_0601CA48', 'if (triche_wagonnet) { triche_wagonnet = false; wagonnet_fin(); }'),
    # fondu de l'écran 0x0600C8D6 (0x0600C8B6, retour vertical) : chacune de ses 5 écritures de COA R = G = B (valeur r0, ou r2 en
    # 0x0600C964) est signalée à palettes.c, qui reconnaît ainsi le fondu par son auteur et non par ses valeurs (docs/fx_palettes.md)
    (0x0600C8D6, 'L_0600C8FC', 'palettes_fondu_ecrit(R[0]);'),
    (0x0600C8D6, 'L_0600C91C', 'palettes_fondu_ecrit(R[0]);'),
    (0x0600C8D6, 'L_0600C93C', 'palettes_fondu_ecrit(R[0]);'),
    (0x0600C8D6, 'L_0600C956', 'palettes_fondu_ecrit(R[0]);'),
    (0x0600C8D6, 'L_0600C964', 'palettes_fondu_ecrit(R[2]);'),
    # composition du NBG0 0x2A663C (jsr en 0x002942C8) dans 0x2942B8 : enfants aiguillés vers l'écran du bas masqués pendant
    # celle-ci quand fenetres_service l'a demandé (fenetres.c)
    (0x002942B8, 'L_002942C4', 'fenetres_masquer_bas();'),
    (0x002942B8, 'L_002942CC', 'fenetres_demasquer_bas();'),
]

# Accroches DS autour d'une routine entière (traduite ou à la main) : (adresse, avant, après). f_<adresse> appelle avant, la routine,
# puis après. La routine ne doit pas finir par un saut calculé (vérifié).
ACCROCHES_ROUTINE = [
    # entrée de salle (décor, grille, drapeaux posés) : salle r0 et entrée r14 (table 0x06020348, seul appelant 0x0600DC74) notées
    # avant, puis la DS construit la salle (salle_ram.c, main.c)
    (0x0601786C, 'salle_ram_entree_debut();', 'salle_ram_entree_fin();'),
    # affichage des objets de l'image : focale de cette liste (rendu.h)
    (0x06018E1C, 'rendu_liste_objets_debut();', ''),
]
if FAMILLE == 'eu':   # compte à rebours compté en 50 Hz : un appel sur 6 sauté (main.c, compte_a_rebours_50hz)
    ACCROCHES_ROUTINE.append((0x0600D05C, 'if (!compte_a_rebours_50hz()) return;', ''))
# Audit (docs/appels_systeme.md, groupe A ; outils/diagnostic/appels_vides.py) : routines de PROGRAM.004 que le jeu
# appelle hors carnet, calcul ou données seulement. Sans cela, appels vides : prix des boutiques (texte {10} faux), achat, tirage...
# Routines du carnet : exécutées en mode carnet par l'aiguillage (call_static), quel que soit l'appel (direct, registre, vecteur) ;
# ce qu'elles appellent tourne donc aussi (ex. 0x2A63B8 -> 0x2A6378, 0x2A6868).
SYSTEME_PARTOUT = [0x002A63B8,   # prix r5 -> monnaies (0x2A5AD0 commande de boutique, 0x2A5B58)
                   0x002A6378,   # richesse : objets 4, 3, 2 (0x2A5B86 achat, 0x2A5B3E, 0x2A6280)
                   0x002A6458,   # division non signée (0x2A5EB8, commande 25 : tirage)
                   0x002A109C,   # barre de vie montrée, *0x0600C060 (0x2A5A2C PV +50, 0x2A5A9C PV max +10)
                   0x002A11B6,   # son *0x290018 (commandes 23 / 24)
                   0x0029FEC2,   # nouvelle partie : PV, points, stock (0x0600D4A4)
                   0x00292438,   # emplacements 0x2B8DA0 vidés (0x0600F23E ; l'init 0x0600CAF8 aussi)
                   0x002938D6,   # système de fenêtres 0x2D0000 créé (natives 0x27DB4A, 0x27E2CC, 0x0600F23E ; l'init 0x0600CAF8 aussi)
                   0x00292368,   # liste VDP1 0x0600DA08 : commandes VDP1 du module de fond (scène 6 : *0x26000C de 445, feux d'artifice)
                   0x0029237A,   # liste VDP1 0x0600DA08 : *0x2FBA08 si > 0 (497 : 0x261400, commandes VDP1 des roses ; 449 : 0x260494)
                   0x00293AC4,   # ferme les écrans système (native 27 0x0027ABEC : scripts 34, 98, 1022 ; 021_0x, 033_06, 059_03, 097_0x)
                   0x00293380]   # commandes NBG1 (natives 0x27C888, 0x27C8F4, 0x27CF48, 0x27CF5A, 0x27E0E4) : modules 497 / 498 (roses)
# Routines de PROGRAM.004 jamais atteintes par le traducteur (appel par registre) : traduites avec le jeu (PLAGES).
ENTREES_SYSTEME = [0x002A0324,   # points 0x2FB02C -= r4, -1 si pas assez (0x2A5D28, commande 1A)
                   0x002929B4, 0x00295AD8, 0x00295DCC,
                   0x002A11E2]   # musique n des messages (23xx) : vide avant, Lance au sol en 037_01 sans musique (docs/dialogues.md)
CODE = [(0x06000000, 0x06080000), (0x0027A000, 0x00285D7C), PLAGE_SYSTEME, (0x00290048, 0x00291262)]
PLAGES_003 = (0x0027A000, 0x00285D7C)   # PROGRAM.003 (natives des scripts)


def verifier(condition, message):
    """Disque USA : erreur si la condition est fausse. Autre disque : avertissement (ATTENTION), l'élément est sauté (une accroche
    ou un écran du disque USA peut ne pas exister ailleurs) ; renvoie la condition."""
    if FAMILLE == 'us':
        assert condition, message
    elif not condition:
        print('ATTENTION ' + message)
    return condition


def dans_code(a):
    return not a & 1 and any(d <= a < f for d, f in CODE)


def litteral(cap, a, o):   # valeur chargée par mov.l @(d,PC),Rn (instruction o en a)
    return cap.r32((a & ~3) + 4 + (o & 0xFF) * 4)


def cibles_auto(cap, t, sauts_seuls=False):
    """Cibles des appels et sauts dynamiques d'une routine traduite `t` (jsr / jmp @Rn), lues dans le code :
    - constante : `mov.l @(d,PC),Rn` dans la routine, Rn servant à un jsr / jmp (registre conservé, entrées d'un aiguillage) ;
    - rappel : constante de code rangée en mémoire ou passée en argument r4-r7 (tâches du système : 0x002A670E(..., 0x0029DFEC)) ;
    - vecteur en RAM : `mov.l @(d,PC),Rm` ; `mov.l @Rm,Rn` ; `jsr` / `jmp @Rn` (cible lue dans l'état de départ, comme VECTEURS) ;
    - table de décalages 16 bits ou 8 bits (signés, depuis le début de la table) : `mov.l @(d,PC),r0` ou `mova` ;
      `mov.w` / `mov.b @(r0,Rm),Rk` ; `add` ; `jmp @Rn` (ex. décalages de libgcc 0x262B7C de PROGRAM.497). Nombre d'entrées :
      borne `mov #k,Rb` + `cmp/hi Rb,Rx` (k + 1) ou `cmp/hs` (k) avant le saut, sinon jusqu'au début de la première cible.
    Un saut vers une variable (ex. *0x002FBA08) reste un appel dynamique.
    sauts_seuls : seulement le premier cas (constante -> jsr / jmp @Rn), sans rappels, vecteurs ni tables."""
    cibles = []
    for d in t._leaders:   # constantes : suivi linéaire depuis chaque début de bloc (bra suivi), registre -> valeur en attente
        pc, attente, fin, vus = d, {}, None, set()
        for _ in range(256):
            if pc in vus:
                break
            vus.add(pc)
            o = cap.r16(pc)
            h, n, m = o >> 12, (o >> 8) & 15, (o >> 4) & 15
            if o & 0xF0FF in (0x400B, 0x402B):            # jsr / jmp @Rn
                if n in attente and dans_code(attente[n]):
                    cibles.append(attente[n])
            if o & 0xF0FF == 0x400B and not sauts_seuls:   # rappel passé en argument (r4-r7, aussi depuis le delay slot)
                ds = cap.r16(pc + 2)
                args = dict(attente)
                if ds & 0xF000 == 0xD000:
                    args[(ds >> 8) & 15] = litteral(cap, pc + 2, ds)
                cibles += [args[r] for r in range(4, 8) if r in args and dans_code(args[r])]
            if (h == 2 and o & 15 in (2, 6)) or h == 1 or (h == 0 and o & 15 == 6):   # rappel rangé en mémoire / sur la pile
                if m in attente and dans_code(attente[m]) and not sauts_seuls:
                    cibles.append(attente[m])
            # lecture mémoire avec Rm (ou r0) comme adresse : la constante était une adresse de données (vecteur, table)
            if (h == 6 and o & 15 <= 2) or h == 5 or o & 0xFE00 == 0x8400:
                attente.pop(m, None)
            if h == 0 and o & 15 in (0xC, 0xD, 0xE):
                attente.pop(m, None)
                attente.pop(0, None)
            if h in (0, 3, 4, 6, 7, 9, 0xE) or o & 0xFF00 in (0xC700, 0xC400, 0xC500, 0xC600):   # écriture de Rn (ou r0)
                attente.pop(n if h != 0xC else 0, None)
            if h == 0xD:
                attente[n] = litteral(cap, pc, o)
            if o & 0xF0FF == 0x400B:                       # après un appel, r0-r7 ne sont plus sûrs
                for r in range(8):
                    attente.pop(r, None)
            if fin is not None:
                if pc >= fin:
                    break
            elif o == 0x000B or o & 0xF0FF == 0x402B:      # rts, jmp : delay slot puis fin
                fin = pc + 2
            elif h == 0xA:                                 # bra : delay slot puis cible
                ds = cap.r16(pc + 2)
                if ds & 0xF000 == 0xD000:
                    attente[(ds >> 8) & 15] = litteral(cap, pc + 2, ds)
                pc += 4 + 2 * ((o & 0xFFF) - 0x1000 if o & 0x800 else o & 0xFFF) - 2
            pc += 2
    if sauts_seuls:
        return cibles
    for pc in t.dynamiques:
        op = cap.r16(pc)
        n = (op >> 8) & 15
        avant = [(pc - 2 * i, cap.r16(pc - 2 * i)) for i in range(1, 16)]
        for i, (a, o) in enumerate(avant[:4]):   # vecteur
            if o & 0xF00F == 0x6002 and (o >> 8) & 15 == n:   # mov.l @Rm,Rn
                m = (o >> 4) & 15
                for a2, o2 in avant[i + 1:i + 5]:
                    if o2 & 0xFF00 == 0xD000 | m << 8:
                        v = cap.r32(litteral(cap, a2, o2))
                        if dans_code(v):
                            cibles.append(v)
                        break
                break
        if op & 0xF0FF == 0x400B:
            continue
        base = None   # jmp @Rn : table relative
        for i, (a, o) in enumerate(avant[:6]):
            if o & 0xF00F == 0x000C and not (i == 1 and avant[0][1] == 0x300C | n << 8 | (o >> 8 & 15) << 4 and n == 0
                                             and avant[2][1] & 0xFF00 == 0xC700):
                break   # table d'octets : seulement la suite exacte mova ; mov.b @(r0,Rm),Rk ; add Rk,r0 ; jmp @r0
            if o & 0xF00F in (0x000C, 0x000D):   # mov.b / mov.w @(r0,Rm),Rk
                taille = 1 if o & 0xF00F == 0x000C else 2
                for a2, o2 in avant[i + 1:i + 6]:
                    if o2 & 0xFF00 == 0xD000:
                        base = litteral(cap, a2, o2)
                        break
                    if o2 & 0xFF00 == 0xC700:
                        base = (a2 & ~3) + 4 + (o2 & 0xFF) * 4
                        break
                break
        if base is None:
            continue
        nb = None
        for i, (a, o) in enumerate(avant):
            if o & 0xF00F in (0x3006, 0x3002):   # cmp/hi Rm,Rn ou cmp/hs Rm,Rn
                m = (o >> 4) & 15
                for a2, o2 in avant[i + 1:]:
                    if o2 & 0xFF00 == 0xE000 | m << 8:
                        nb = (o2 & 0xFF) + (1 if o & 0xF00F == 0x3006 else 0)
                        break
                break
        fin = base + taille * (nb if nb is not None else 64)
        for k in range(nb if nb is not None else 64):
            if base + taille * k >= fin:
                break
            if taille == 1:
                d = cap.r16((base + k) & ~1) >> (0 if (base + k) & 1 else 8) & 0xFF   # Capture : lecture 16 bits seulement
                c = base + (d - 0x100 if d & 0x80 else d)
            else:
                d = cap.r16(base + 2 * k)
                c = base + (d - 0x10000 if d & 0x8000 else d)
            if not dans_code(c):
                break
            cibles.append(c)
            if nb is None and base < c < fin:   # la table s'arrête où le code commence
                fin = c
    return cibles


def cibles_scripts_effets(cap):
    cibles = []
    for adr in SCRIPTS_EFFETS:
        for i in range(64):
            etape, appli = cap.r32(adr + 8 * i), cap.r32(adr + 8 * i + 4)
            if not etape and not appli:
                break
            cibles += [c for c in (etape, appli) if c]
    return cibles


def cibles_tables(cap):
    cibles = []
    for adr, n in TABLES_SAUTS:
        for i in range(n):
            v = cap.r32(adr + 4 * i)
            code = (0x0600C000 <= v < 0x06030000) if adr >= 0x06000000 else (0x0027A000 <= v < A(0x00285D7C))   # PROGRAM.002/005 ou 003
            if not code or v & 1 or adr <= v <= adr + 4 * i:   # fin : hors du code ou dans la table
                break
            cibles.append(v)
    for adr, n in TABLES_PAIRES:
        for i in range(n):
            if cap.r32(adr + 8 * i) == 0xFFFFFFFF:
                break
            cibles.append(cap.r32(adr + 8 * i + 4))
    for adr, n in TABLES_RELATIVES:
        fin = adr + 2 * n
        for i in range(n):
            if adr + 2 * i >= fin:   # la table s'arrête où le code commence (autre disque : une entrée de moins, ex. 0x2A58A8)
                break
            d = cap.r16(adr + 2 * i)
            c = adr + (d - 0x10000 if d & 0x8000 else d)
            cibles.append(c)
            if adr < c < fin:
                fin = c
    return cibles


# Table de vecteurs de PROGRAM.005 (0x06024000-0x0602409C, appels dynamiques : ex. 0x0602409C dans la condition native 0x284556).
VECTEURS_005 = (0x06024000, 0x060240A0)


# Boucle d'image du jeu 0x0600CB88 (PROGRAM.002) : traduite telle quelle et exécutée sans fin par la coroutine du jeu (saturn_rt.c).
# Elle contient aussi le changement de salle (0x0600CC80..0x0600CEDC, retour en 0x0600CB44). docs/decompilation.md §5
BOUCLE_JEU = 0x0600CB88
# L'init 0x0600CAF8 / 0x0600CAD0 tombe dans la boucle : la routine traduite s'arrête là (return), saturn_rt.c lance ensuite la boucle.
ARRETS = frozenset({BOUCLE_JEU})
Traducteur.arrets = ARRETS
# 0x0600E22C : état 5 de 0x060FDD44, atteint par jmp @r0 depuis 0x0600CCC8 (cible calculée : le traducteur ne la suit pas).
SUITE_BOUCLE = [0x0600E22C]

# Disque choisi (DS_FAMILLE, outils/commun/adresses.py) : les adresses USA des listes deviennent celles du disque. Les valeurs
# déduites d'autres (VECTEURS_TITRE, ARRETS, suite de copies du titre) sont refaites après. USA : rien ne change.
if FAMILLE != 'us':
    adapter_module(globals(), [
        'PLAGES', 'VECTEURS_SON', 'ENTREES_INIT', 'ENTREES_SALLE', 'INTERRUPTIONS', 'VECTEURS', 'SERVICES', 'A_LA_MAIN',
        'REMPLACEES', 'MODULES', 'MODULE_FX_LZSS', 'MODULE_FIN', 'MODULE_ENTREES', 'MODULE_SERVICES', 'MODULE_A_LA_MAIN',
        'MODULE_ACCROCHES', 'MODULE_ROUTINES_CHAUDES', 'TITRE_SAUTS_INTERNES', 'TITRE_ATTENTES', 'TITRE_ATTENTES_RETOUR',
        'TITRE_SERVICES', 'TITRE_ENTREES', 'CREDITS_ATTENTES', 'CREDITS_SERVICES', 'CREDITS_ENTREES', 'VECTEURS_CREDITS',
        'VECTEURS_TITRE_506', 'SYSTEME_JEU', 'FENETRES_JEU', 'TABLES_SAUTS', 'TABLES_RELATIVES', 'TABLES_PAIRES',
        'SCRIPTS_EFFETS', 'CARNET', 'FIN_CARNET', 'PLAGE_SYSTEME', 'SERVICES_SYSTEME', 'ECRANS_SCRIPT', 'ACCROCHES_DS',
        'ACCROCHES_ROUTINE', 'SYSTEME_PARTOUT', 'ENTREES_SYSTEME', 'CODE', 'PLAGES_003', 'VECTEURS_005', 'BOUCLE_JEU',
        'SUITE_BOUCLE', 'TITRE_FIN_CODE', 'CREDITS_FIN_CODE'])
    TITRE_SAUTS_INTERNES[A(0x060360BC)] = [A(0x06036104) + 4 * k for k in range(-16, 1)]
    VECTEURS_TITRE = VECTEURS_TITRE_506 + VECTEURS_CREDITS
    ARRETS = frozenset({BOUCLE_JEU})
    Traducteur.arrets = ARRETS


def traduire_modules(disque, hi, lo, jeu):
    """Traduit chaque module de MODULES_SALLE, chargé en MODULE_BASE dans une copie de l'état de départ : routines atteintes depuis
    MODULE_BASE (appels statiques et cibles_auto). Renvoie {(n, adresse): texte C}. `jeu` : routines traduites du jeu, appelées
    directement (CALL_F) ; les autres appels hors du module passent par call_static."""
    lire = ouvrir_disque(disque)
    textes = {}
    liste = [(n, MODULE_BASE, MODULE_FIN.get(n), {}, (), (), MODULE_SERVICES.get(n, ())) for n in MODULES_SALLE]
    liste.append((MODULE_TITRE, TITRE_BASE, TITRE_FIN_CODE, TITRE_SAUTS_INTERNES, TITRE_ATTENTES, TITRE_ATTENTES_RETOUR,
                  TITRE_SERVICES))
    liste.append((MODULE_CREDITS, CREDITS_BASE, CREDITS_FIN_CODE, {}, CREDITS_ATTENTES, (), CREDITS_SERVICES))
    for n, base, fin_code, sauts, attentes, retours, services in liste:
        contenu = lire(n)
        hi_m, lo_m = bytearray(hi), bytearray(lo)
        if base >= 0x06000000:
            hi_m[base - 0x06000000:base - 0x06000000 + len(contenu)] = contenu
        else:
            lo_m[base - 0x00200000:base - 0x00200000 + len(contenu)] = contenu
        cap = Capture(hi_m, lo_m)
        plage = (base, fin_code or base + len(contenu))
        internes = {c for cs in sauts.values() for c in cs}   # cibles des sauts internes : dans leur routine, pas des routines
        CODE.append(plage)   # cibles_auto : code du module
        sources, externes, a_traiter = {}, set(), [base] + (TITRE_ENTREES if n == MODULE_TITRE else CREDITS_ENTREES if n == MODULE_CREDITS else MODULE_ENTREES.get(n, []))
        try:
            while a_traiter:
                e = a_traiter.pop()
                if e in sources or e in services:
                    continue
                if not plage[0] <= e < plage[1]:
                    externes.add(e)
                    continue
                t = Traducteur(cap, sauts, attentes, retours)
                try:
                    sources[e] = t.emettre(e, 'c')
                except NotImplementedError as x:
                    print('module %d : %08X non traduite (%s)' % (n, e, x))
                    continue
                a_traiter += list(t.appels) + [c for c in cibles_auto(cap, t) if plage[0] <= c < plage[1] and c not in internes]
        finally:
            CODE.remove(plage)
        for a, texte in sources.items():
            texte = texte.replace('static void f_%08X(void) {' % a, 'void m%03d_%08X(void) {' % (n, a), 1)
            texte = re.sub(r'CALL\(0x([0-9A-F]{8})U\);',
                           lambda m: ('CALL_F(0x%sU, m%03d_%s);' % (m.group(1), n, m.group(1)) if int(m.group(1), 16) in sources
                                      else 'CALL_F(0x%sU, f_%s);' % (m.group(1), m.group(1)) if int(m.group(1), 16) in jeu
                                      else m.group(0)), texte)
            textes[(n, a)] = texte
        for a in MODULE_A_LA_MAIN.get(n, []):
            assert (n, a) in textes, 'MODULE_A_LA_MAIN : %08X non traduite (module %d)' % (a, n)
            textes[(n, a)] = '// m%03d_%08X : à la main, ds/include/module_%d.h' % (n, a, n)
        avant_locaux = dict(textes)   # effets des appels : textes traduits tels quels
        for a in MODULE_ROUTINES_CHAUDES.get(n, []):
            if a in MODULE_A_LA_MAIN.get(n, []):
                continue
            assert (n, a) in textes, 'MODULE_ROUTINES_CHAUDES : %08X non traduite (module %d)' % (a, n)
            texte = routine_chaude(n, a, avant_locaux)
            if texte is None:
                print('module %d : %08X gardée telle quelle (routines chaudes : forme non prévue)' % (n, a))
            else:
                textes[(n, a)] = texte
        for (m, a), (avant, apres) in MODULE_ACCROCHES.items():
            if m != n or a in MODULE_A_LA_MAIN.get(n, []):
                continue
            entete = 'void m%03d_%08X(void) {' % (n, a)
            assert (n, a) in textes and textes[(n, a)].count(entete) == 1, 'MODULE_ACCROCHES : %08X non traduite (module %d)' % (a, n)
            assert 'SAUT_DYN(' not in textes[(n, a)], 'MODULE_ACCROCHES : %08X finit par un saut calculé' % a
            textes[(n, a)] = (textes[(n, a)].replace(entete, 'static void e%03d_%08X(void) {' % (n, a), 1)
                              + '\nvoid m%03d_%08X(void) { %s e%03d_%08X(); %s }' % (n, a, avant, n, a, apres))
        etat = lambda e: 'jeu' if e in jeu else 'NON traduite (appel vide en jeu)'
        print('module %d : %d routines ; appels hors module : %s' % (n, len(sources), ', '.join('%08X %s' % (e, etat(e)) for e in sorted(externes)) or 'aucun'))
    return textes


def ecrire_modules(modules, adresses, sources):
    """Un fichier C par module (ds/modules/m<n>.c), compilé et lié à part à l'adresse de sa zone (ds/modules.sh), chargé depuis la ROM
    à la demande (modules.c). Table d'entrées en tête (section .modtable) : adresse Saturn -> routine. Déclarations des routines
    du jeu : ds/include/saturn_fdecl.h. docs/modules_a_la_demande.md"""
    racine = os.path.join(RACINE, 'ds')
    dossier = os.path.join(racine, 'modules')
    os.makedirs(dossier, exist_ok=True)
    for f in os.listdir(dossier):
        if re.fullmatch(r'm\d+\.c', f):
            os.remove(os.path.join(dossier, f))
    open(os.path.join(racine, 'include', 'saturn_fdecl.h'), 'w', encoding='utf-8', newline='\n').write(
        '// Généré par generer_saturn_c.py : routines traduites du jeu (appelées par les modules).\n'
        + ''.join('void f_%08X(void);\n' % a for a in adresses))
    numeros = sorted({n for n, _ in modules})
    for n in numeros:
        mods = sorted(a for m, a in modules if m == n)
        L = ['// Généré par outils/traduction/generer_saturn_c.py : module PROGRAM.%d, lié à part (ds/modules.sh).' % n,
             '#include "saturn_rt.h"', '#include "saturn_fdecl.h"', '#include "modules.h"', '']
        L += ['void m%03d_%08X(void);' % (n, a) for a in mods]
        L.append('')
        if n in MODULE_A_LA_MAIN:
            L += ['#include "module_%d.h"' % n, '']
        if any('_en_ligne(' in modules[(n, a)] for a in mods):   # routines chaudes (MODULE_ROUTINES_CHAUDES)
            L += ['#include "acces_en_ligne.h"', '']
        if any(m == n and a not in MODULE_A_LA_MAIN.get(n, []) for m, a in MODULE_ACCROCHES):
            L += MODULE_ACCROCHES_DECL + ['']
        L.append('const struct module_entree module_entrees[] __attribute__((section(".modtable"), used)) = {')
        L += ['\t{0x%08XU, m%03d_%08X},' % (a, n, a) for a in mods]
        L.append('\t{0, 0}')
        L.append('};')
        L.append('')
        L += [modules[(n, a)] + '\n' for a in mods]
        open(os.path.join(dossier, 'm%d.c' % n), 'w', encoding='utf-8', newline='\n').write('\n'.join(L))
    zone = lambda n: 'MODULE_ZONE_TITRE' if n in (MODULE_TITRE, MODULE_CREDITS) else 'MODULE_ZONE_SALLE'
    open(os.path.join(racine, 'include', 'modules_liste.h'), 'w', encoding='utf-8', newline='\n').write(
        '// Généré par generer_saturn_c.py : modules traduits (n°, zone).\n#define MODULES_LISTE \\\n'
        + ' \\\n'.join('\t{%d, %s}' % (n, zone(n)) + ',' for n in numeros) + '\n')
    open(os.path.join(racine, 'modules', 'liste.txt'), 'w').write('\n'.join('%d %s' % (n, 'titre' if n in (MODULE_TITRE, MODULE_CREDITS) else 'salle') for n in numeros) + '\n')


def main():
    disque = sys.argv[1] if len(sys.argv) > 1 else DISQUE_DEFAUT
    cibles_dyn = []
    fichier_dyn = sys.argv[2] if len(sys.argv) > 2 else os.path.join(os.path.dirname(__file__), 'cibles_dynamiques.txt')
    if os.path.exists(fichier_dyn):
        cibles_dyn = [int(l.split()[0], 16) for l in open(fichier_dyn) if l.strip() and not l.startswith('#')]
        cibles_dyn = [c for c in map(A_ou_rien, cibles_dyn) if c is not None]   # disque choisi
    hi, lo, vdp2, depart = demarrage(disque)
    cap = Capture(hi, lo)
    vec005 = [v for v in (cap.r32(a) for a in range(VECTEURS_005[0], VECTEURS_005[1], 4)) if 0x06024000 <= v < 0x06030000 and not v & 1
              and v != A(0x06029C1C)]   # 0x06024040 -> 0x06029C1C : données, pas du code
    # 0x060125C8 : vidage de la file de copies VRAM (0x060126B0), appelé par le service de fin d'image 0x0601257C (saturn_rt.c).
    # Il n'était atteint par aucun appel traduit : appel vide, rien n'arrivait jamais en VRAM (carnet noir sur DS).
    titre = [cap.r32(v) for v in VECTEURS_TITRE]   # cibles du jeu ici, celles de PROGRAM.004 avec le carnet (plus bas)
    son = [v for v in (cap.r32(VECTEURS_SON[0] + 4 * k) for k in range(VECTEURS_SON[1])) if A(0x00290048) <= v < A(0x00291410) and not v & 1]
    a_traiter = son + [BOUCLE_JEU] + SUITE_BOUCLE + [A(0x0600E1C8), A(0x002A5884), A(0x060125C8)] + vec005 + ENTREES_INIT + ENTREES_SALLE + INTERRUPTIONS + [cap.r32(v) for v in VECTEURS] + ENTREES_SYSTEME + cibles_dyn + cibles_tables(cap) + [v for v in titre if not PLAGE_SYSTEME[0] <= v < PLAGE_SYSTEME[1]]
    sources = {}
    appels = {}
    while a_traiter:
        e = a_traiter.pop()
        if e in sources or e in SERVICES or e in MODULES or not dans_plage(e):
            continue
        t = Traducteur(cap)
        sources[e] = t.emettre(e, 'c')
        appels[e] = list(t.appels)
        a_traiter += list(t.appels)
        # PROGRAM.006 : appels par registre (jsr @r0, r0 chargé dans deux branches), ex. 0x2901A8 -> 0x290C5C / 0x290C64 (lecture
        # GFS synchrone / asynchrone vers la RAM son). Sans cela : appels vides, aucun fichier du son lu (musique muette, gel en
        # attente du jingle 0x290608). Les cibles de PROGRAM.006 seulement.
        if 0x00290000 <= e < A(0x00291410):
            a_traiter += [c for c in cibles_auto(cap, t) if A(0x00290048) <= c < A(0x00291262)]
        # PROGRAM.003 : natives qui finissent par `mov.l @(d,PC),r0 ; jmp @r0` vers une suite commune (ex. 738 = 0x002808D6 ->
        # 0x0027EB42 : copie l'arrivée en 0x060FDD7A, 0x060FDD44 = 7 ; fin de la cinématique du sous-marin 056_05 -> 056_06).
        # Sans cela : appel vide, le changement de salle demandé par le script n'avait jamais lieu (18 suites).
        if PLAGES_003[0] <= e < PLAGES_003[1]:
            a_traiter += [c for c in cibles_auto(cap, t, sauts_seuls=True) if PLAGES_003[0] <= c < PLAGES_003[1]]
    # Carnet : routines de PROGRAM.004 atteintes depuis 0x002A0E50 (y compris par les routines déjà traduites qu'il appelle).
    carnet = {}
    services_systeme = (set(SERVICES) - {A(0x00296968)}) | set(SERVICES_SYSTEME)
    # + cibles dynamiques de PROGRAM.004 (ex. 0x2A138C) : hors PLAGES, la liste principale les ignorait (appel vide).
    a_traiter, vus = [CARNET] + SYSTEME_JEU + FENETRES_JEU + cibles_scripts_effets(cap) + \
        [c for c in cibles_dyn + titre + cibles_tables(cap) if PLAGE_SYSTEME[0] <= c < PLAGE_SYSTEME[1]], set()
    # (cibles_tables : ex. 0x297000, dessin des pages F0xx ; hors PLAGES, la liste principale les ignorait)
    while a_traiter:
        e = a_traiter.pop()
        if e in vus or e in services_systeme or e in MODULES:
            continue
        vus.add(e)
        if e in sources:
            a_traiter += appels[e]
            continue
        if not (dans_plage(e) or PLAGE_SYSTEME[0] <= e < PLAGE_SYSTEME[1]):
            continue
        t = Traducteur(cap)
        try:
            carnet[e] = t.emettre(e, 'c')
        except NotImplementedError as x:   # cible lue dans le code qui n'est pas une routine : appel vide, signalé
            print('carnet : %08X non traduite (%s)' % (e, x))
            continue
        a_traiter += list(t.appels) + cibles_auto(cap, t)
    # Appels vers une routine traduite : CALL_F(adresse, f_adresse) (saturn_rt.h : appel direct).
    # Depuis le reste du jeu, un appel vers une routine du carnet passe par l'aiguillage (call_static), qui la garde.
    def directs(texte, cibles):
        return re.sub(r'CALL\(0x([0-9A-F]{8})U\);',
                      lambda m: 'CALL_F(0x%sU, f_%s);' % (m.group(1), m.group(1)) if int(m.group(1), 16) in cibles else m.group(0),
                      texte)
    for a in sources:
        sources[a] = directs(sources[a], sources)
    for a in carnet:
        carnet[a] = directs(carnet[a], set(sources) | set(carnet))
    for retour, cible in ECRANS_SCRIPT:
        # appel suivi du saut au bloc de retour (goto) ou du bloc de retour lui-même (sh2_traducteur.py _emettre_c)
        avant = re.compile(r'CALL\(0x%08XU\);(?=\n(?:\t// suite\n)?(?:\tgoto L_%08X;|L_%08X:))' % (cible, retour, retour))
        f = [a for a in sources if avant.search(sources[a])]
        if not verifier(len(f) == 1, 'ECRANS_SCRIPT : appel %08X -> %08X introuvable' % (retour, cible)):
            continue
        sources[f[0]] = avant.sub('CALL_SYSTEME(0x%08XU);' % cible, sources[f[0]])
    garde = set(carnet)
    modules = traduire_modules(disque, hi, lo, set(sources) - garde)
    for a in sources:
        sources[a] = re.sub(r'^static void f_', 'void f_', sources[a], flags=re.M)
    for a in carnet:
        carnet[a] = re.sub(r'^static void f_', 'void f_', carnet[a], flags=re.M)
    # Utiliser un objet : 0x2A0E50 appelle 0x2A1034 après la fermeture du carnet (fin de 0x294164) ; l'effet et son message
    # tournent dans le jeu, pas dans le carnet. Hors mode carnet pendant 0x2A1034 (docs/objets.md).
    if FIN_CARNET in carnet:
        carnet[FIN_CARNET] = (carnet[FIN_CARNET].replace('void f_%08X(void) {' % FIN_CARNET, 'static void g_%08X(void) {' % FIN_CARNET, 1)
                              + '\nvoid f_%08X(void) { saturn_systeme_actif = false; g_%08X(); SAUTS(); saturn_systeme_actif = true; }'
                              % (FIN_CARNET, FIN_CARNET))
    sources.update(carnet)
    for a, etiquette, code in ACCROCHES_DS:
        motif = '\n%s: __attribute__((unused));\n' % etiquette
        if not verifier(a in sources and sources[a].count(motif) == 1, 'ACCROCHES_DS : %s introuvable dans %08X' % (etiquette, a)):
            continue
        sources[a] = sources[a].replace(motif, motif + '\t' + code + '\n', 1)
    # A_LA_MAIN : la traduction reste lue pour ses sauts (SAUT_DYN) : ses appelants font SAUTS() comme avant.
    sauteuses_main = {'f_%08X' % a for a in A_LA_MAIN + list(REMPLACEES) if a in sources and 'SAUT_DYN(' in sources[a]}
    for a in A_LA_MAIN:   # après le carnet : 0x2A4CC4 est une routine du système (PROGRAM.004)
        assert a in sources, 'A_LA_MAIN : %08X non traduite' % a
        sources[a] = 'void m_%08X(void);   // saturn_main.c\nvoid f_%08X(void) { m_%08X(); }' % (a, a, a)
    for a, f in REMPLACEES.items():
        if not verifier(a in sources and a not in A_LA_MAIN, 'REMPLACEES : %08X non traduite ou aussi dans A_LA_MAIN' % a):
            continue
        sources[a] = 'void %s(void);   // routines_ds.c\nvoid f_%08X(void) { %s(); }' % (f, a, f)
    for a, avant, apres in ACCROCHES_ROUTINE:
        entete = 'void f_%08X(void) {' % a
        if not verifier(a in sources and sources[a].count(entete) == 1, 'ACCROCHES_ROUTINE : %08X non traduite' % a):
            continue
        assert 'SAUT_DYN(' not in sources[a] and 'f_%08X' % a not in sauteuses_main, 'ACCROCHES_ROUTINE : %08X finit par un saut calculé' % a
        sources[a] = (sources[a].replace(entete, 'static void e_%08X(void) {' % a, 1)
                      + '\nvoid f_%08X(void) { %s e_%08X(); %s }' % (a, avant, a, apres))
    # Sauts (jmp @Rn) en attente : une routine qui finit par SAUT_DYN note sa cible ; l'appelant l'exécute aussitôt
    # (CALL_FS = CALL_F + SAUTS(), saturn_rt.h ; call_static le fait toujours). Seuls les appels directs vers ces routines en ont besoin.
    sauteuses = {'f_%08X' % a for a in sources if 'SAUT_DYN(' in sources[a]} | sauteuses_main
    sauteuses |= {'m%03d_%08X' % k for k, t in modules.items() if 'SAUT_DYN(' in t}
    def avec_sauts(texte):
        return re.sub(r'\bCALL_F\((0x[0-9A-F]{8}U, ((?:m\d{3}_|f_)[0-9A-F]{8}))\)',
                      lambda m: ('CALL_FS(%s)' if m.group(2) in sauteuses else 'CALL_F(%s)') % m.group(1), texte)
    for a in sources:
        sources[a] = avec_sauts(sources[a])
    for k in modules:
        modules[k] = avec_sauts(modules[k])
    print('sauts en attente : %d routines (jeu et modules) finissent par un jmp calculé' % len(sauteuses))
    adresses = sorted(sources)
    L = ['// Fichier généré par outils/traduction/generer_saturn_c.py à partir du code SH-2 de Dark Savior : ne pas modifier, ne pas versionner.',
         '// Compilé par parties (saturn_logique_N.c, voir PARTIES dans le générateur) : seul, ce fichier ne contient rien.',
         '#ifdef PARTIE', '#include "saturn_rt.h"', '']
    for a in adresses:
        L.append('void f_%08X(void);' % a)
    L.append('')
    textes = [sources[a] for a in adresses]
    taille = sum(len(t) for t in textes)
    partie, cumul = 0, 0
    L.append('#if PARTIE == 0')
    for texte in textes:
        if cumul >= taille * (partie + 1) // PARTIES and partie < PARTIES - 1:
            partie += 1
            L += ['#endif', '#if PARTIE == %d' % partie]
        L.append(texte)
        L.append('')
        cumul += len(texte)
    L += ['#endif', '', '#if PARTIE == %d' % (PARTIES - 1)]
    L.append('#define CS_NB %du' % len(adresses))
    L.append('static const uint32_t cs_adr[CS_NB] = {')
    L += ['\t0x%08XU,' % (a | (1 if (a in garde and a != CARNET) else 0)) for a in adresses]
    L.append('};')
    L.append('static void (*const cs_fn[CS_NB])(void) = {')
    L += ['\tf_%08X,' % a for a in adresses]
    L.append('};')
    L.append('')
    L.append('static void aiguiller(uint32_t a) {')
    L.append('\tif (a - saturn_module_base < saturn_module_taille) {')
    L.append('\t\tif (!module_appeler(a))')
    L.append('\t\t\tsaturn_service(a);')
    L.append('\t\treturn;')
    L.append('\t}')
    # Aiguillage par table triée (adresse, routine) + recherche dichotomique, au lieu d'un switch de ~2800 cas (87 Ko de code
    # ; table : 8 octets par routine). Bit 0 de l'adresse (toujours paire sur SH-2) = routine du carnet gardée.
    # docs/ram.md.
    if CARNET in sources:
        L.append('\tif (a == 0x%08XU) {   // ouverture du carnet : les écrans du système s\'exécutent jusqu\'à sa fermeture' % CARNET)
        L.append('\t\tsaturn_systeme_actif = true;')
        L.append('\t\tf_%08X();' % CARNET)
        L.append('\t\tSAUTS();   // en mode carnet, comme la routine qui a sauté')
        L.append('\t\tsaturn_systeme_actif = false;')
        L.append('\t\treturn;')
        L.append('\t}')
    partout = [a for a in SYSTEME_PARTOUT if a in carnet]
    verifier(len(partout) == len(SYSTEME_PARTOUT), 'SYSTEME_PARTOUT : %s absentes du carnet'
             % ', '.join('%08X' % a for a in SYSTEME_PARTOUT if a not in carnet))
    L.append('\t// routines du carnet appelées aussi par le jeu (SYSTEME_PARTOUT, docs/appels_systeme.md) : en mode carnet')
    L.append('\tif (!saturn_systeme_actif && (%s)) {' % ' || '.join('a == 0x%08XU' % a for a in partout))
    L.append('\t\tCALL_SYSTEME(a);')
    L.append('\t\treturn;')
    L.append('\t}')
    # Petite table des dernières cibles (docs/performance.md §2, appels par l'aiguillage) : après les cas ci-dessus (modules, carnet), une
    # routine déjà trouvée est appelée sans recherche. Case = (a ^ a >> 7) >> 1, 64 cases ; a ^ 1 (impair, jamais une adresse d'appel) :
    # case vide à 0 jamais prise. Routine du carnet (bit 0 à 1) : gardée aussi, prise seulement en mode carnet ou titre, comme après la
    # recherche (profil d'Aru, écran des slots : aiguiller 80 ms sur 345, routines du carnet jamais gardées avant).
    L.append('\tstatic uint32_t cc_adr[64];')
    L.append('\tstatic void (*cc_fn[64])(void);')
    L.append('\tstatic bool cc_carnet[64];')
    L.append('\tconst uint32_t k = ((a ^ (a >> 7)) >> 1) & 63;')
    L.append('\tif (cc_adr[k] == (a ^ 1u) && (!cc_carnet[k] || saturn_systeme_actif || saturn_titre_actif)) {')
    L.append('\t\tcc_fn[k]();')
    L.append('\t\treturn;')
    L.append('\t}')
    L.append('\tuint32_t b = 0, h = CS_NB;')
    L.append('\twhile (b < h) {')
    L.append('\t\tuint32_t m = (b + h) >> 1;')
    L.append('\t\tif ((cs_adr[m] & ~1u) < a)')
    L.append('\t\t\tb = m + 1;')
    L.append('\t\telse')
    L.append('\t\t\th = m;')
    L.append('\t}')
    L.append('\t// routine du carnet appelée hors du carnet (et de l\'écran titre) : comportement d\'avant (appel vide ou service DS)')
    L.append('\tif (b < CS_NB && (cs_adr[b] & ~1u) == a && (!(cs_adr[b] & 1u) || saturn_systeme_actif || saturn_titre_actif)) {')
    L.append('\t\tcc_adr[k] = a ^ 1u;')
    L.append('\t\tcc_fn[k] = cs_fn[b];')
    L.append('\t\tcc_carnet[k] = cs_adr[b] & 1u;')
    L.append('\t\tcs_fn[b]();')
    L.append('\t\treturn;')
    L.append('\t}')
    L.append('\tsaturn_service(a);   // service DS (CD, attentes...) ou routine non traduite (son, VDP) : appel vide')
    L.append('}')
    L.append('')
    L.append('// Sauts en attente (SAUT_DYN) exécutés dans l\'ordre : chaque cible peut en noter un autre (interpréteur de script 0x06019A1E).')
    L.append('void saturn_sauts(void) {')
    L.append('\twhile (saturn_saut) {')
    L.append('\t\tuint32_t b = saturn_saut;')
    L.append('\t\tsaturn_saut = 0;')
    L.append('\t\taiguiller(b);')
    L.append('\t}')
    L.append('}')
    L.append('')
    L.append('void call_static(uint32_t a) {')
    L.append('\taiguiller(a);')
    L.append('\tSAUTS();')
    L.append('}')
    L.append('')
    L += ['#endif', '#endif']
    sortie = os.path.join(RACINE, 'ds', 'source', 'saturn_logique.c')
    open(sortie, 'w', encoding='utf-8', newline='\n').write('\n'.join(L) + '\n')
    dossier = os.path.dirname(sortie)
    for f in os.listdir(dossier):
        if re.fullmatch(r'saturn_logique_\d+\.c', f):
            os.remove(os.path.join(dossier, f))
    for n in range(PARTIES):
        open(os.path.join(dossier, 'saturn_logique_%d.c' % n), 'w', encoding='utf-8', newline='\n').write(
            '// Généré par outils/traduction/generer_saturn_c.py : partie %d de saturn_logique.c (compilées en parallèle).\n'
            '#define PARTIE %d\n#include "saturn_logique.c"\n' % (n, n))
    ecrire_modules(modules, adresses, sources)
    nf = os.path.join(RACINE, 'ds', 'nitrofiles', 'saturn')
    os.makedirs(nf, exist_ok=True)
    # État de départ : entrée de l'init du jeu 0x0600CAF8 (la DS fait l'init, le titre et l'entrée en salle : saturn_rt.c).
    # La traduction (cap) et le VDP2 viennent de l'état après l'entrée dans la salle (vecteurs et code identiques).
    open(os.path.join(nf, 'hi.bin'), 'wb').write(bytes(depart[0]))
    open(os.path.join(nf, 'lo.bin'), 'wb').write(bytes(depart[1]))
    open(os.path.join(nf, 'vdp2.bin'), 'wb').write(bytes(vdp2))   # VRAM 0x60000-0x7FFFF puis CRAM : saturn_rt.c
    print('%d routines (dont %d du carnet), %d de modules, %d lignes -> %s' % (len(adresses), len(garde), len(modules), len(L), sortie))


if __name__ == '__main__':   # importable (outils/diagnostic/traceur.py)
    main()
