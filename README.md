# Dark Savior DS

Portage de **Dark Savior** (Climax Entertainment, Sega Saturn, 1996), jeu d'action et d'aventure en 3D isométrique, sur
**Nintendo DS**.

Le programme du jeu, lu sur votre propre disque, est traduit en C à la construction et tourne sur la DS. La DS remplace le
matériel de la Saturn (affichage 3D et fonds, son, disque, manette, sauvegarde) ; l'écran du haut montre le jeu, l'écran du bas
sert aux fenêtres et au carnet.

## Avertissement légal

- Ce dépôt ne contient **aucune ROM, aucune donnée et aucun code du jeu**. Seul le code du portage est ici.
- Il faut **votre propre exemplaire** du jeu (version **US**) et en faire vous-même l'image.
- Projet de fans, **non affilié** à Sega, à Climax Entertainment ni à leurs ayants droit.
- **Ne distribuez pas** la ROM que vous construisez : elle contient les données du jeu.

## État du projet

- Le jeu se joue du titre jusqu'à Jailer's Island (prologue, bateau, boss, premier Parallel). La suite n'a pas encore été
  jouée en entier : des défauts y sont possibles.
- Marchent : décor 3D, personnages, combats, son et musique, fenêtres de texte, carnet (écran tactile), boutique, sauvegardes.
- La vitesse varie selon les salles : certaines tournent moins vite que sur Saturn.

## Ce qu'il faut

- **Windows** (seul système essayé).
- **devkitPro** (compilateur pour la DS) : https://devkitpro.org/wiki/Getting_Started, installateur Windows ;
  cocher **NDS Development** (`nds-dev`).
- **L'image du disque US** au format BIN/CUE, avec ces noms exacts :
  - `Dark Savior (USA).cue`
  - `Dark Savior (USA) (Track 1).bin` (piste de données, **117 952 800 octets**)
  - `Dark Savior (USA) (Track 2).bin` (pistes audio)

  Une image faite à partir du disque US (par exemple une traduction) convient aussi : la glisser sur `construire.bat`. Elle
  reste choisie pour les constructions suivantes ; pour revenir à l'image de `jeu\`, supprimer `ds\.disque`. Les images
  européenne et japonaise se glissent de la même façon.
- De la place : au moins 1 Go en plus de l'image (fichiers extraits ~90 Mo, construction ~200 Mo dans le dépôt, et une
  copie de travail dans le dossier de devkitPro).

## Générer la ROM, pas à pas

1. **Installer devkitPro** dans `C:\devkitPro` (dossier par défaut), avec `nds-dev`.
   Ailleurs : indiquer son dossier une fois, dans une invite de commandes : `setx DEVKITPRO "D:\chemin\devkitPro"`, puis
   ouvrir une nouvelle fenêtre.
2. **Télécharger le dépôt** : bouton *Code > Download ZIP* sur GitHub puis décompresser, ou `git clone`.
3. **Placer l'image du disque** dans le dossier `jeu\` du dépôt (à côté de `PUT ISO FILES HERE.txt`).
4. **Lancer `installer.bat`** (une seule fois) : il installe Python dans le shell de devkitPro.
   Attendu : `Python est installé dans msys2.`
5. **Lancer `construire.bat`**. La première fois, il extrait les fichiers du disque (dans `extrait\`), traduit tout le
   programme du jeu puis compile : c'est la construction la plus longue. Les suivantes ne refont que ce qui a changé.
   Attendu à la fin : la taille de la ROM et aucune ligne `ERREUR`.
6. **La ROM** est `ds\DarkSaviorDS.nds`.

## Jouer

- **Émulateur** : [melonDS](https://melonds.kuribo64.net/). Pour garder les sauvegardes, activer la carte SD (réglages de
  l'émulateur, onglet DLDI : activer, avec « Sync SD to folder » vers un dossier). melonDS n'écrit ce dossier qu'à l'arrêt de
  l'émulation.
- **Vraie DS** : copier `DarkSaviorDS.nds` sur la carte SD d'un linker (carte flash) et le lancer.
- **Sauvegardes** : fichier `DarkSaviorDS.sav` à côté de la ROM (ou à la racine de la carte SD). Sans carte SD, le jeu
  sauvegarde mais rien n'est gardé à l'arrêt.

### Touches

| DS | Saturn |
|---|---|
| Croix | Croix |
| A | A |
| B | B |
| Y | C |
| X | X (carnet) |
| Start | Start |
| L / R | L / R (caméra) ; X et Y avec L ou R tenu : Z et Y (zoom) |
| Écran tactile | carnet |

## Problèmes fréquents

- **`devkitPro introuvable`** : devkitPro n'est pas dans `C:\devkitPro` ; faire le `setx DEVKITPRO` de l'étape 1.
- **`python3: command not found`** : lancer `installer.bat` (étape 4).
- **`Image du disque introuvable`** : vérifier les noms exacts des fichiers dans `jeu\` (étape 3).
- **Le jeu ne garde pas les sauvegardes** sur melonDS : activer DLDI et la synchronisation de la carte SD (voir *Jouer*).

## Pour aller plus loin

- `ds\` : programme DS (C, libnds) ; `ds\construire.sh` enchaîne les étapes.
- `outils\traduction\` : traducteur du code SH-2 de la Saturn en C, exécuté à la construction.
- `outils\extraction\`, `outils\son\` : lecture du disque, préparation des salles, textures et du son.
- `reglages\` : réglages lus à la construction (`performances.xml` : saut d'images en option).
- Bugs : ouvrir une *issue* sur GitHub en indiquant la salle et ce qui se passe.
- Licence du code du portage : **GPL-3.0** (`LICENSE`). Le jeu reste la propriété de ses ayants droit.
