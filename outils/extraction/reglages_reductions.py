#!/usr/bin/env python3
"""reglages/reductions.xml -> pixels des textures réduites de moitié (reductions.bin) + table (reglages_reductions.h).
Appelé par ds/construire.sh. Usage : reglages_reductions.py entree.xml dossier_disque sortie.bin sortie.h
Réduction : chaque bloc de 2 x 2 points donne sa couleur la plus présente (égalité : haut-gauche, haut-droite, bas-gauche,
bas-droite), comme outils/diagnostic/apercu_reduction.py. Pixels 4 bits comme dans le fichier de la carte (point gauche dans les
bits hauts) : salle.c les lit comme ceux de la carte. Taille et place d'une texture : descripteur [a][c] en 4 x n° du fichier,
largeur (((c>>6)&15)+1)*8, hauteur ((c&63)+1)*2 (0x060191B8), pixels en (a & 0xFFFC) x 8 - 0x7800 (salle.c, pixels_position)."""
import hashlib, os, re, struct, sys

# Analyseur minimal sans expat (le Python de msys2 n'a pas pyexpat), comme reglages_titrages.py.
# Une ligne <carte> par carte en général. Une carte peut avoir en plus des lignes propres à une salle : quand une carte a plusieurs
# lignes, celle dont « salles » ne nomme qu'une salle (« 056_07 ») vaut pour cette salle seule et y remplace la ligne de la carte
# (ses ids sont la liste complète de la salle) ; la ligne qui reste vaut pour les autres salles de la carte.
def _lignes(chemin):
    """[(fichier, [n° des salles nommées], ids)] de reglages/reductions.xml."""
    txt = re.sub(r"<!--.*?-->", "", open(chemin, encoding="utf-8").read(), flags=re.S)
    res = []
    for m in re.finditer(r"<carte\b([^>]*?)/?>", txt):
        attr = dict(re.findall(r'([\w-]+)\s*=\s*"([^"]*)"', m.group(1)))
        try:
            f = int(attr["fichier"], 10)
        except (KeyError, ValueError):
            sys.exit("reglages_reductions : <carte> sans fichier=\"0xx\" valable")
        if not 8 <= f <= 107:
            sys.exit(f"reglages_reductions : fichier {f} n'est pas une carte (008-107)")
        ids = set()
        for p in attr.get("ids", "").replace(" ", "").split(","):
            if not p:
                continue
            a, _, b = p.partition("-")
            try:
                a, b = int(a), int(b or a)
            except ValueError:
                sys.exit(f"reglages_reductions : carte {f:03d} : « {p} » n'est pas un n° ni a-b")
            if not 0 <= a <= b <= 511:
                sys.exit(f"reglages_reductions : carte {f:03d} : « {p} » hors de 0..511")
            ids |= set(range(a, b + 1))
        salles = attr.get("salles", "").split()
        res.append((f, salles, sorted(ids)))
    return res

def lire_tout(chemin):
    """({fichier: [n°]} lignes des cartes, {(fichier, salle): [n°]} lignes propres à une salle)."""
    par = {}
    for f, salles, ids in _lignes(chemin):
        par.setdefault(f, []).append((salles, ids))
    cartes, propres = {}, {}
    for f, lignes in par.items():
        if len(lignes) == 1:
            cartes[f] = lignes[0][1]
            continue
        reste = []
        for salles, ids in lignes:
            if len(salles) != 1:
                reste.append(ids)
                continue
            nom = salles[0]
            m = re.fullmatch(r"(\d{3})_(\d{2})", nom)
            if not m or int(m.group(1)) != f:
                sys.exit(f"reglages_reductions : carte {f:03d} : salle « {nom} » n'est pas une salle de cette carte (0xx_yy)")
            if (f, int(m.group(2))) in propres:
                sys.exit(f"reglages_reductions : salle {nom} en double")
            propres[(f, int(m.group(2)))] = ids
        if len(reste) > 1:
            sys.exit(f"reglages_reductions : carte {f:03d} : plusieurs lignes pour toute la carte (une seule sans salle unique)")
        if reste:
            cartes[f] = reste[0]
    return cartes, propres

def lire(chemin):
    """{fichier: [n° triés]} : lignes des cartes (sans les lignes propres à une salle)."""
    return lire_tout(chemin)[0]

def ids_salle(cartes, propres, f, s):
    """Textures réduites dans la salle s de la carte f."""
    return set(propres.get((f, s), cartes.get(f, ())))

def reduire(px, w, h):
    """Points (0-15, ligne par ligne) w x h -> w/2 x h/2."""
    r = []
    for y in range(h // 2):
        for x in range(w // 2):
            bl = [px[(2 * y + j) * w + 2 * x + i] for j in (0, 1) for i in (0, 1)]
            m = max(bl.count(v) for v in bl)
            r.append(next(v for v in bl if bl.count(v) == m))
    return r

TOUTE = 0xFFFF   # ligne de toute la carte

# Disque autre que l'USA d'origine (ISO traduite : cartes reprises du JP, docs/vram_textures.md « Autres disques ») : une texture
# peut y avoir un autre n° (056 : +2). reglages/reductions_empreintes.txt (versionné, refait à chaque construction sur l'USA
# d'origine : construire.sh met DS_DISQUE_USA_ORIGINE=1) garde l'empreinte de chaque texture nommée dans reductions.xml ; sur un
# autre disque, chaque n° est retrouvé par son empreinte (le plus proche s'il y en a plusieurs) ; sinon, si le même n° a la même
# taille (affiche reprise du JP à la même place), il est gardé ; sinon la texture reste en taille réelle.
def empreinte(b, n):
    """« LxH-md5 » : taille et pixels de la texture n de la carte b (MD5, 8 chiffres), None si le descripteur est vide."""
    a, c = struct.unpack(">HH", b[4 * n:4 * n + 4])
    if not (a or c):
        return None
    w, h = (((c >> 6) & 15) + 1) * 8, ((c & 63) + 1) * 2
    off = (a & 0xFFFC) * 8 - 0x7800
    raw = b[off:off + w * h // 2] if off >= 0 else b""
    return "%dx%d-%s" % (w, h, hashlib.md5(raw).hexdigest()[:8])

def empreintes_ecrire(chemin, disque, lignes):
    l = ["# Généré par outils/extraction/reglages_reductions.py (construction sur le disque USA d'origine). NE PAS ÉDITER.",
         "# Empreinte (taille + pixels) des textures de reductions.xml : carte, n°, empreinte. Sert à les retrouver sur un autre disque."]
    for f in sorted({f for f, _, _ in lignes}):
        b = open(os.path.join(disque, "PROGRAM.%03d" % f), "rb").read()
        l += ["%03d %d %s" % (f, n, empreinte(b, n)) for n in sorted({n for g, _, nums in lignes if g == f for n in nums})]
    txt = "\n".join(l) + "\n"
    if not os.path.exists(chemin) or open(chemin, encoding="utf-8").read() != txt:
        open(chemin, "w", encoding="utf-8", newline="\n").write(txt)

def retrouver(chemin, disque, lignes):
    """Lignes avec les n° du disque donné ; écrit ce qui a bougé. Les n° de reductions.xml sont ceux du disque USA (planche :
    extraire_textures_salles.py lit extrait/disc_us) : empreinte lue dans extrait/disc_us s'il est là (n° ajoutés depuis la
    dernière construction USA compris), sinon dans reductions_empreintes.txt."""
    us = os.path.join(os.path.dirname(os.path.abspath(disque)), "disc_us")
    if not os.path.isfile(os.path.join(us, "PROGRAM.008")):
        us = None
    if not os.path.exists(chemin) and not us:
        print("reductions : disque modifié, %s absent : n° de reductions.xml pris tels quels" % os.path.basename(chemin))
        return lignes
    ref = {}
    if os.path.exists(chemin):
        for t in open(chemin, encoding="utf-8"):
            if t.strip() and not t.startswith("#"):
                f, n, e = t.split()
                ref[(int(f), int(n))] = e
    res, bouge, place, absent = [], 0, 0, []
    for f, salle, nums in lignes:
        b = open(os.path.join(disque, "PROGRAM.%03d" % f), "rb").read()
        bu = open(os.path.join(us, "PROGRAM.%03d" % f), "rb").read() if us else None
        tous = {}
        for i in range(512):
            tous.setdefault(empreinte(b, i), []).append(i)
        nouv = set()
        for n in nums:
            e = empreinte(bu, n) if bu else ref.get((f, n))
            if e is None or empreinte(b, n) == e:
                nouv.add(n)
            elif e in tous:
                nouv.add(min(tous[e], key=lambda i: abs(i - n))); bouge += 1
            elif (empreinte(b, n) or "").split("-")[0] == e.split("-")[0]:
                nouv.add(n); place += 1
            else:
                absent.append("%03d/%d" % (f, n))
        res.append((f, salle, sorted(nouv)))
    if bouge or place or absent:
        print("reductions : disque modifié : %d n° retrouvés ailleurs, %d autres images de même taille gardées, %d textures "
              "absentes (taille réelle) %s" % (bouge, place, len(absent), " ".join(sorted(set(absent)))))
    return res

def main():
    xml, disque, sortie_bin, sortie_h = sys.argv[1:5]
    cartes, propres = lire_tout(xml)
    lignes = sorted([(f, TOUTE, ids) for f, ids in cartes.items()] + [(f, s, ids) for (f, s), ids in propres.items()])
    emp = os.path.join(os.path.dirname(os.path.abspath(xml)), "reductions_empreintes.txt")
    if os.environ.get("DS_DISQUE_USA_ORIGINE") == "1":
        empreintes_ecrire(emp, disque, lignes)
    else:
        lignes = retrouver(emp, disque, lignes)
    donnees, deja, table = bytearray(), {}, []
    for f, salle, nums in lignes:
        b = open(os.path.join(disque, "PROGRAM.%03d" % f), "rb").read()
        for n in nums:
            a, c = struct.unpack(">HH", b[4 * n:4 * n + 4])
            if not (a or c):
                sys.exit(f"reglages_reductions : carte {f:03d} : texture {n} vide (pas de descripteur)")
            w, h = (((c >> 6) & 15) + 1) * 8, ((c & 63) + 1) * 2
            off = (a & 0xFFFC) * 8 - 0x7800
            raw = b[off:off + w * h // 2].ljust(w * h // 2, b"\0") if off >= 0 else bytes(w * h // 2)
            px = [(raw[k // 2] >> (4 if k % 2 == 0 else 0)) & 15 for k in range(w * h)]
            r = reduire(px, w, h)
            o = bytes((r[k] << 4) | r[k + 1] for k in range(0, len(r), 2))
            if o not in deja:   # même image dans deux cartes (011 et 078) ou deux lignes : une seule copie
                deja[o] = len(donnees)
                donnees += o + bytes(-len(o) % 4)
            table.append((f, salle, n, deja[o]))
    # 8 octets par ligne (audit RAM, docs/ram.md) : carte et salle sur un octet, 0xFF = ligne de
    # toute la carte (TOUTE) ; même ordre de tri que les valeurs d'origine tant qu'aucune salle n'atteint 0xFF (vérifié ici)
    for f, salle, n, o in table:
        if not (f < 0x100 and (salle == TOUTE or salle < 0xFF) and n < 0x10000 and o < 1 << 32):
            sys.exit(f"reglages_reductions : ligne ({f}, {salle}, {n}, {o}) hors du format 8 octets")
    table = [(f, 0xFF if s == TOUTE else s, n, o) for f, s, n, o in table]
    open(sortie_bin, "wb").write(donnees)
    l = ["// Généré par outils/extraction/reglages_reductions.py depuis reglages/reductions.xml. NE PAS ÉDITER.",
         "#ifndef REGLAGES_REDUCTIONS_H", "#define REGLAGES_REDUCTIONS_H", "#include <stdint.h>", "",
         "// Textures réduites de moitié : fichier de la carte, salle dans la carte (0xFF : ligne de toute la carte), n° de texture,",
         "// place des pixels réduits dans reductions.bin (rangés dans salles.pak par verifier_salles). Trié par fichier, salle, n°. 8 octets par ligne.",
         "typedef struct { uint8_t fichier, salle; uint16_t numero; uint32_t off; } Reduction;",
         "#define REDUCTION_TOUTE 0xFF",
         f"#define REDUCTIONS_NB {len(table)}",
         "static const Reduction REDUCTIONS[] = {"]
    l += ["\t{%d, 0x%X, %d, %d}," % t for t in table] or ["\t{0xFF, 0xFF, 0, 0},"]
    l += ["};", "", "// Salles qui ont leur propre ligne (elle y remplace celle de la carte) : fichier, salle.",
          "typedef struct { uint16_t fichier, salle; } ReductionSalle;",
          f"#define REDUCTIONS_SALLES_NB {len(propres)}",
          "static const ReductionSalle REDUCTIONS_SALLES[] = {"]
    l += ["\t{%d, %d}," % k for k in sorted(propres)] or ["\t{0xFFFF, 0xFFFF},"]
    l += ["};", "", "#endif", ""]
    txt = "\n".join(l)
    if not os.path.exists(sortie_h) or open(sortie_h, encoding="utf-8").read() != txt:   # date gardée : pas de recompilation
        open(sortie_h, "w", encoding="utf-8", newline="\n").write(txt)
    print(f"reductions : {len(table)} textures, {len(donnees)} octets, {len(propres)} salle(s) avec leur propre ligne")
    textures_us(disque, os.path.join(os.path.dirname(sortie_h), "textures_us.h"))

def textures_us(disque, sortie):
    """include/textures_us.h (viewer.c seul) : n° USA (celui de reductions.xml et de la planche) des textures du disque construit
    dont le n° diffère (cartes reprises du JP par DSTrad : 056 = USA + 2), retrouvées par empreinte dans extrait/disc_us ;
    0xFFFF = image absente du disque USA. Vide sur le disque USA ou sans extrait/disc_us."""
    us = os.path.join(os.path.dirname(os.path.abspath(disque)), "disc_us")
    t = []
    if os.path.isfile(os.path.join(us, "PROGRAM.008")) and os.path.abspath(us) != os.path.abspath(disque):
        for f in range(8, 108):
            try:
                b, bu = (open(os.path.join(d, "PROGRAM.%03d" % f), "rb").read() for d in (disque, us))
            except OSError:
                continue
            if b[:0x800] == bu[:0x800] and b[0x7800:0x40000] == bu[0x7800:0x40000]:
                continue
            tous = {}
            for i in range(512):
                tous.setdefault(empreinte(bu, i), []).append(i)
            for i in range(512):
                e = empreinte(b, i)
                if e is None:
                    continue
                n = min(tous[e], key=lambda k: abs(k - i)) if e in tous else 0xFFFF
                if n != i:
                    t.append((f, i, n))
    l = ["// Généré par outils/extraction/reglages_reductions.py (textures_us). NE PAS ÉDITER. Lu par viewer.c seul.",
         "#ifndef TEXTURES_US_H", "#define TEXTURES_US_H", "#include <stdint.h>", "",
         "// Carte, n° de texture du disque construit, n° USA (reductions.xml) ; 0xFFFF : absente du disque USA. Seulement les n° qui diffèrent.",
         "typedef struct { uint8_t fichier; uint16_t numero, us; } TextureUs;",
         f"#define TEXTURES_US_NB {len(t)}",
         "static const TextureUs TEXTURES_US[] = {"]
    l += ["\t{%d, %d, 0x%X}," % x for x in t] or ["\t{0, 0, 0},"]
    l += ["};", "", "#endif", ""]
    txt = "\n".join(l)
    if not os.path.exists(sortie) or open(sortie, encoding="utf-8").read() != txt:
        open(sortie, "w", encoding="utf-8", newline="\n").write(txt)

if __name__ == "__main__":
    main()
