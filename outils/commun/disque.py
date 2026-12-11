"""Reconnaît l'image du disque donnée à la construction (appelé par ds/construire.sh ; docs/organisation.md « Disque »).

Usage : python disque.py <image : .cue, piste 1 en .bin, ou .iso> <dossier extrait>
Écrit quatre lignes : chemin de la piste 1, dossier où extraire ses fichiers, libellé du disque, famille (us, jp, eu). Code
de sortie 1 (message sur la sortie d'erreur) si l'image n'est pas lisible ou si son programme n'est pas connu.

Le portage accroche le code traduit à des adresses du disque USA. On reconnaît la « famille de code » à PROGRAM.001, 003 et 005
(lecteur CD, natives des scripts, logique), que les traductions et patchs d'un disque ne changent pas. Le reste (textes,
images, cartes, palettes, mots de code patchés) est lu sur le disque choisi, quel qu'il soit : l'ISO traduite de DSTrad est
donc prise telle quelle. Europe et Japon : programme déplacé ; leurs adresses viennent de reglages/adresses_<famille>.txt
(outils/commun/adresses.py, docs/chantiers.md, « Autres versions du disque »).
"""
import hashlib
import os
import re
import sys

sys.dont_write_bytecode = True
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from init_jeu import ouvrir_disque   # noqa: E402

# SHA-1 de PROGRAM.001 + 003 + 005 bout à bout
FAMILLES = {
    '93e022b0a4b132c81ff1eca66b1edb8f0a2171b9': 'us',
    '0a86719fcd6065959cf7762e8931363b9710cf88': 'eu',
    '71bec4ddb0043c3d00c7520ab92afd9f8aa9f138': 'jp',
}
# SHA-1 de tous les fichiers PROGRAM.* bout à bout, disques d'origine : famille -> (empreinte, dossier, libellé)
ORIGINES = {'us': ('a9d4069333bea01b28d9267d95e90870434159ba', 'disc_us', "USA d'origine"),
            'jp': ('26d9aba5c16250b274ea7f5ff94bfa693668ee04', 'disc_jp', "Japon d'origine"),
            'eu': ('1148a4f325b88c8445760e9d9b4d40a90250365b', 'disc_eu', "Europe d'origine")}
NOMS = {'us': 'USA', 'jp': 'Japon', 'eu': 'Europe'}


def piste_1(chemin):
    """Image de la piste de données : le .bin / .iso donné, ou la 1re piste MODE1 d'un .cue."""
    if not chemin.lower().endswith('.cue'):
        return chemin
    fichier = None
    for ligne in open(chemin, encoding='latin-1'):
        m = re.match(r'\s*FILE\s+"([^"]+)"', ligne) or re.match(r'\s*FILE\s+(\S+)', ligne)
        if m:
            fichier = m.group(1)
        elif re.match(r'\s*TRACK\s+\d+\s+MODE1', ligne) and fichier:
            return os.path.join(os.path.dirname(os.path.abspath(chemin)), fichier)
    sys.exit('disque : aucune piste de données (MODE1) dans %s' % chemin)


def reconnaitre(chemin, extrait):
    image = piste_1(chemin)
    if not os.path.isfile(image):
        sys.exit('disque : image introuvable : %s' % image)
    try:
        lire = ouvrir_disque(image)
    except (KeyError, IndexError, ValueError):
        sys.exit('disque : %s ne ressemble pas à la piste 1 de Dark Savior (dossier D_SAVIOR introuvable)' % image)
    if not {1, 3, 5} <= set(lire.numeros):
        sys.exit('disque : %s : fichiers du programme absents' % image)
    famille = FAMILLES.get(hashlib.sha1(b''.join(lire(n) for n in (1, 3, 5))).hexdigest())
    if famille is None:
        sys.exit('disque : %s : programme du jeu inconnu (ni USA, ni Europe, ni Japon)' % os.path.basename(image))
    empreinte, dossier, libelle = ORIGINES[famille]
    if hashlib.sha1(b''.join(lire(n) for n in lire.numeros)).hexdigest() == empreinte:
        return image, os.path.join(extrait, dossier), libelle, famille
    nom = re.sub(r'\s*\(Track 0*1\)$', '', os.path.splitext(os.path.basename(image))[0], flags=re.I)
    dossier = 'disc_' + (re.sub(r'[^a-z0-9]+', '_', nom.lower()).strip('_') or 'autre')
    if dossier in ('disc_dark_savior_usa', 'disc_dark_savior_japan', 'disc_dark_savior_europe'):
        dossier = 'disc_%s_modifie' % famille   # même nom que l'original, contenu modifié : ne pas écraser l'original
    return image, os.path.join(extrait, dossier), '%s modifié (%s)' % (NOMS[famille], nom), famille


if __name__ == '__main__':
    if len(sys.argv) != 3:
        sys.exit(__doc__.split('\n\n')[1])
    sys.stdout.reconfigure(encoding='utf-8', newline='\n')   # lu par construire.sh (read), même avec un Python Windows
    for ligne in reconnaitre(sys.argv[1], sys.argv[2]):
        print(ligne)
