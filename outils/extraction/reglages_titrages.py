#!/usr/bin/env python3
"""reglages/titrages.xml -> ds/include/reglages_titrages.h (appelé par ds/construire.sh). Usage : reglages_titrages.py entree.xml sortie.h"""
import re, sys, unicodedata

# Analyseur minimal sans expat (le Python de msys2 n'a pas pyexpat) : balises <global .../> et <titrage .../> à attributs.
class El:
    def __init__(self, tag, attr):
        self.tag, self.attr = tag, attr
    def get(self, a, d=None):
        return self.attr.get(a, d)

def lire(chemin):
    txt = open(chemin, encoding="utf-8").read()
    txt = re.sub(r"<!--.*?-->", "", txt, flags=re.S)
    els = []
    for m in re.finditer(r"<(global|titrage)\b([^>]*?)/?>", txt):
        attr = dict(re.findall(r'([\w-]+)\s*=\s*"([^"]*)"', m.group(2)))
        els.append(El(m.group(1), attr))
    return els

def ident(nom):
    s = unicodedata.normalize("NFD", nom).encode("ascii", "ignore").decode()
    return re.sub(r"[^A-Z0-9]+", "_", s.upper()).strip("_")

def entier(el, a, lo, hi, defaut=None):
    v = el.get(a, defaut)
    if v is None:
        sys.exit(f"reglages_titrages : attribut '{a}' manquant ({el.get('nom', 'global')})")
    try:
        n = int(v)
    except ValueError:
        sys.exit(f"reglages_titrages : '{a}'='{v}' n'est pas un entier ({el.get('nom', 'global')})")
    if not lo <= n <= hi:
        sys.exit(f"reglages_titrages : '{a}'={n} hors de {lo}..{hi} ({el.get('nom', 'global')})")
    return n

els = lire(sys.argv[1])
g = next((e for e in els if e.tag == "global"), None)
if g is None:
    sys.exit("reglages_titrages : balise <global> manquante")
glob = {a: entier(g, a, 0, 64) for a in ("espacement_px", "bordure_px", "espace_px")}
sortie = ["// Généré par outils/extraction/reglages_titrages.py depuis reglages/titrages.xml. NE PAS ÉDITER.",
          "#ifndef REGLAGES_TITRAGES_H", "#define REGLAGES_TITRAGES_H", ""]
sortie += [f"#define REG_{a.upper()} {v}" for a, v in glob.items()]
vus = set()
# Inscriptions de combat qui peuvent être montrées sur les deux écrans à la fois (fenetres.c, ZONES)
DEUX_ECRANS = ("BARRE_DE_VIE", "BARRE_DE_VIE_COMBAT", "BARRE_DE_VIE_ENNEMI", "PORTRAIT_BARRE_DE_VIE", "PORTRAIT_BARRE_DE_VIE_COMBAT", "PORTRAIT_BARRE_DE_VIE_ENNEMI", "ECRANS_DE_COMBAT", "PAUSE")
table = []   # titrages 0x295B80 branchés : {n° d'image, x, y, écran}
for t in [e for e in els if e.tag == "titrage"]:
    nom = t.get("nom") or sys.exit("reglages_titrages : <titrage> sans nom")
    i = ident(nom)
    if i in vus:
        sys.exit(f"reglages_titrages : nom en double : {nom}")
    vus.add(i)
    x, y = entier(t, "x", 0, 256), entier(t, "y", 0, 192)
    ecran = entier(t, "ecran", 0, 2)   # 0 bas, 1 haut, 2 les deux (inscriptions de combat seulement)
    if ecran == 2 and i not in DEUX_ECRANS:
        sys.exit(f"reglages_titrages : ecran=2 (les deux écrans) n'est permis que pour les inscriptions de combat ({nom})")
    branche = t.get("branche", "non")
    if branche not in ("oui", "non"):
        sys.exit(f"reglages_titrages : branche doit être oui/non ({nom})")
    if branche == "oui" and ecran != 0 and i not in ("TIMER_BATEAU", "BARRE_DE_VIE", "BARRE_DE_VIE_COMBAT", "BARRE_DE_VIE_ENNEMI", "PORTRAIT_BARRE_DE_VIE", "PORTRAIT_BARRE_DE_VIE_COMBAT", "PORTRAIT_BARRE_DE_VIE_ENNEMI", "ECRANS_DE_COMBAT", "PAUSE", "MENU_DES_SAUVEGARDES", "BOUTIQUE_MONNAIES", "BOUTIQUE_OBJET_VENDU", "PORTRAIT_DE_DIALOGUE", "LEGENDE") and not i.startswith("TITRAGE_"):
        sys.exit(f"reglages_titrages : '{nom}' ne peut être qu'en bas (ecran=0) pour l'instant (seuls Timer Bateau, les barres de vie et les écrans de combat vont en haut)")
    m = re.match(r"Titrage (\d+)", nom)
    if m and branche == "oui":
        table.append(f"{{{int(m.group(1))}, {x}, {y}, {ecran}}}")
    sortie.append("")
    sortie.append(f"// {nom}" + ("" if branche == "oui" else " (réservé, non branché)"))
    sortie.append(f"#define REG_{i}_X {x}\n#define REG_{i}_Y {y}\n#define REG_{i}_ECRAN {ecran}")
    sortie.append(f"#define REG_{i}_BRANCHE {1 if branche == 'oui' else 0}")
    for a in ("espacement_px", "bordure_px", "espace_px"):
        sortie.append(f"#define REG_{i}_{a.upper()} {entier(t, a, 0, 64, str(glob[a]))}")
sortie += ["", "// Titrages branchés (n° d'image de 0x295B80, pivot, écran) ; fin = n° 255", "#define REG_TITRAGES_OUI " + ", ".join(table + ["{255, 0, 0, 0}"]), "", "#endif", ""]
open(sys.argv[2], "w", encoding="utf-8", newline="\n").write("\n".join(sortie))
