"""Adresses du disque choisi (docs/chantiers.md §5, « Autres versions du disque »).

Le portage est écrit aux adresses du disque USA. Pour un autre disque (Japon, Europe), la table reglages/adresses_<famille>.txt
(outils/traduction/adresses_disque.py) donne l'adresse de chaque routine ou variable citée par le portage dans ce disque.
Famille : variable DS_FAMILLE (us, jp, eu), posée par ds/construire.sh d'après outils/commun/disque.py ; us par défaut.

- générateur, init du jeu, traducteur : A(adresse USA) -> adresse du disque ; adapter(objet) fait de même dans une liste,
  un dictionnaire, une chaîne (0x<8 chiffres>, L_<adresse>, f_<adresse>) ;
- code DS : A(0x<adresse USA>u) (macro de ds/include/adresses_disque.h, écrit par ecrire_entete) ; routines f_<adresse USA>
  appelées par le code DS : renommées par le même en-tête (alias, hors code généré).
"""
import os
import re

RACINE = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
FAMILLE = os.environ.get('DS_FAMILLE', 'us') or 'us'
SANS = object()   # adresse sans équivalent dans le disque


def charger(famille):
    """{adresse USA: adresse du disque, ou SANS} ; {} pour l'USA."""
    if famille == 'us':
        return {}
    t = {}
    for l in open(os.path.join(RACINE, 'reglages', 'adresses_%s.txt' % famille), encoding='utf-8'):
        if l.startswith('#') or not l.strip():
            continue
        _, us, autre = l.split()[:3]
        t[int(us, 16)] = SANS if autre.startswith('-') else int(autre, 16)
    return t


TABLE = charger(FAMILLE)


def A(v):
    """Adresse USA -> adresse du disque choisi (bits hauts gardés : 0x2xxxxxxx sans cache...). Hors table : inchangée."""
    if not TABLE or not isinstance(v, int):
        return v
    b = v & 0x0FFFFFFF
    r = TABLE.get(b, b)
    if r is SANS:
        raise KeyError('adresse %08X sans équivalent dans le disque %s (reglages/adresses_%s.txt)' % (v, FAMILLE, FAMILLE))
    return (v & 0xF0000000) | r


def A_ou_rien(v):
    """Comme A, None si sans équivalent."""
    try:
        return A(v)
    except KeyError:
        return None


_HEX = re.compile(r'\b(0x|L_|f_|e_|g_)([0-9A-F]{8})(?![0-9A-Fa-f])')


def adapter(o, nom=''):
    """A appliqué aux entiers (adresses de la RAM Saturn) et aux adresses écrites dans les chaînes, dans o et ses éléments.
    Liste : un élément sans équivalent est retiré (signalé)."""
    if not TABLE:
        return o
    if isinstance(o, bool):
        return o
    if isinstance(o, int):
        b = o & 0x0FFFFFFF
        return A(o) if (0x00200000 <= b < 0x00300000 or 0x06002000 <= b < 0x06100000) else o
    if isinstance(o, str):
        return _HEX.sub(lambda m: m.group(1) + '%08X' % adapter(int(m.group(2), 16)), o)
    if isinstance(o, list):
        out = []
        for x in o:
            try:
                out.append(adapter(x, nom))
            except KeyError as e:
                print('%s : retiré (%s)' % (nom, e.args[0]))
        return out
    if isinstance(o, tuple):
        return tuple(adapter(x, nom) for x in o)
    if isinstance(o, (set, frozenset)):
        return type(o)(adapter(list(o), nom))
    if isinstance(o, dict):
        out = {}
        for k, v in o.items():
            try:
                out[adapter(k, nom)] = adapter(v, nom)
            except KeyError as e:
                print('%s : retiré (%s)' % (nom, e.args[0]))
        return out
    return o


def adapter_module(g, noms):
    """adapter() sur les variables globales `noms` du dictionnaire g (globals() d'un module)."""
    for n in noms:
        g[n] = adapter(g[n], n)


# Code DS : littéraux à passer par A(). Une adresse dont la place change dans un disque, sauf les bornes de pages (multiples de
# 0x1000 et 0x...FFF : pages prêtées, zones d'accès direct, saturn_rt.h / saturn_rt.c, qui découpent la RAM et non le programme) ; la banque
# de messages (fichier lu en 0x2B9000, 0x2C0000 dans le disque japonais) est une vraie adresse.
PAGES_ADRESSES = {0x002B9000}
FAMILLES_AUTRES = ('jp', 'eu')


def a_traduire():
    """Adresses USA du code DS à écrire A(...) : celles qui changent dans au moins un autre disque."""
    out = set()
    for f in FAMILLES_AUTRES:
        if not os.path.isfile(os.path.join(RACINE, 'reglages', 'adresses_%s.txt' % f)):
            continue
        for us, autre in charger(f).items():
            if autre != us and (us & 0xFFF not in (0, 0xFFF) or us in PAGES_ADRESSES):
                out.add(us)
    return out


def ecrire_entete(chemin, famille=FAMILLE, routines=()):
    """ds/include/adresses_disque.h : A(x) pour la famille ; alias des routines f_<USA> citées par le code DS (pas dans le code
    généré, qui définit SATURN_GENERE). Écrit seulement si le contenu change (date gardée : pas de recompilation)."""
    L = ['// Généré par ds/construire.sh (outils/commun/adresses.py) pour le disque %s : ne pas modifier.' % famille,
         '// A(0x<adresse USA>u) : adresse du disque choisi (reglages/adresses_<famille>.txt, docs/chantiers.md §5).',
         '#pragma once']
    if famille == 'us':
        L.append('#define A(x) (x)')
        L.append('#define DISQUE_FAMILLE_%s 1' % famille.upper())
    else:
        t = charger(famille)
        L.append('#define A(x) A_##x')
        L.append('#define DISQUE_FAMILLE_%s 1' % famille.upper())
        for us in sorted(a_traduire() | set(k for k, v in t.items() if v is SANS)):
            v = t.get(us, us)
            for s in ('u', ''):   # A(0x...u) et A(0x...) : même type C qu'écrit
                if v is SANS:   # erreur de compilation si le code DS s'en sert : à traiter (adresses_disque.py, « sans équivalent »)
                    L.append('#define A_0x%08X%s A_SANS_EQUIVALENT_%s_0x%08X' % (us, s, famille.upper(), us))
                else:
                    L.append('#define A_0x%08X%s 0x%08X%s' % (us, s, v, s))
        L.append('#ifndef SATURN_GENERE')
        for r in sorted(routines):
            v = t.get(r, r)
            if v is SANS:
                L.append('#define f_%08X f_SANS_EQUIVALENT_%08X' % (r, r))
            elif v != r:
                L.append('#define f_%08X f_%08X' % (r, v))
        L.append('#endif')
    texte = '\n'.join(L) + '\n'
    if not os.path.isfile(chemin) or open(chemin, encoding='utf-8').read() != texte:
        open(chemin, 'w', encoding='utf-8', newline='\n').write(texte)


if __name__ == '__main__':   # construire.sh : en-tête du code DS pour DS_FAMILLE
    import sys
    sys.stdout.reconfigure(encoding='utf-8')
    ds = os.path.join(RACINE, 'ds')
    routines = set()
    for d in ('source', 'include'):
        for f in os.listdir(os.path.join(ds, d)):
            if f.endswith(('.c', '.h')) and not re.match(r'saturn_logique|saturn_fdecl|adresses_disque', f):
                routines |= {int(x, 16) for x in re.findall(r'\bf_([0-9A-F]{8})\b',
                                                             open(os.path.join(ds, d, f), encoding='utf-8', errors='replace').read())}
    ecrire_entete(os.path.join(ds, 'include', 'adresses_disque.h'), FAMILLE, routines)
