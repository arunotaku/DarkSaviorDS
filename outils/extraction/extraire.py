"""Extrait les fichiers PROGRAM.* de l'image du disque Saturn du joueur (appelé par ds/construire.sh).

Usage : python extraire.py <image (piste 1 en .bin, ou .iso)> <dossier de sortie>
Lecteur ISO 9660 du projet (outils/commun/init_jeu.py, ouvrir_disque). Un fichier déjà extrait et identique n'est pas réécrit
(sa date reste : la construction ne refait rien). Le fichier .extrait, écrit à la fin, marque une extraction complète.
"""
import os
import sys

sys.dont_write_bytecode = True
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'commun'))
from init_jeu import ouvrir_disque   # noqa: E402

image, sortie = sys.argv[1], sys.argv[2]
try:
    lire = ouvrir_disque(image)
except (KeyError, IndexError, ValueError):
    sys.exit('extraire : %s ne ressemble pas à la piste 1 de Dark Savior (dossier D_SAVIOR introuvable)' % image)
os.makedirs(sortie, exist_ok=True)
ecrits = 0
for n in lire.numeros:
    chemin = os.path.join(sortie, 'PROGRAM.%03d' % n)
    donnees = lire(n)
    if os.path.isfile(chemin) and os.path.getsize(chemin) == len(donnees) and open(chemin, 'rb').read() == donnees:
        continue
    open(chemin, 'wb').write(donnees)
    ecrits += 1
open(os.path.join(sortie, '.extrait'), 'w').write('%d\n' % len(lire.numeros))
print('extraire : %d fichiers PROGRAM.*, %d écrits' % (len(lire.numeros), ecrits))
