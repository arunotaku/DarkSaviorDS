"""Écrit A(0x<adresse>) autour des adresses du code DS qui changent dans un autre disque (docs/chantiers.md §5).

Usage : python adresses_code_ds.py [--verifier]
  sans option : réécrit ds/source/*.c et ds/include/*.h (hors fichiers générés et extras locaux) ; relançable (déjà écrites :
                laissées) ;
  --verifier  : liste seulement les adresses à écrire A(...) (code de sortie 1 s'il y en a) : à lancer après avoir écrit du
                code DS avec de nouvelles adresses.

Adresses prises : outils/commun/adresses.py a_traduire() (tables reglages/adresses_jp.txt et adresses_eu.txt : celles dont la
place change, sans les bornes de pages). Écriture : 8 chiffres majuscules, suffixe gardé (u ou rien : même type C qu'avant).
Commentaires et chaînes : inchangés. Valeur avec des bits hauts (miroir 0x2xxxxxxx...) : signalée, à écrire à la main.
"""
import os
import re
import sys

ICI = os.path.dirname(os.path.abspath(__file__))
RACINE = os.path.dirname(os.path.dirname(ICI))
sys.path.insert(0, os.path.join(RACINE, 'outils', 'commun'))
from adresses import a_traduire   # noqa: E402

GENERES = re.compile(r'^(saturn_logique.*|reglages_\w+\.h|liens_salles\.h|modules_liste\.h|saturn_fdecl\.h|adresses_disque\.h)$')
# extras locaux (ds/construire.sh EXTRAS) : code USA à la main, pas construit pour un autre disque
EXTRAS = {'saturn_main.c', 'feux_445.c', 'module_445.h', 'module_445_noyaux.h', 'module_497.h'}
LITTERAL = re.compile(r'(?<![\w.])0[xX]([0-9A-Fa-f]{1,8})([uUlL]*)(?![\w.])')


def morceaux(texte):
    """(code ?, morceau) : commentaires, chaînes et caractères à part."""
    i, n, debut = 0, len(texte), 0
    while i < n:
        c = texte[i]
        if texte.startswith('//', i) or texte.startswith('/*', i) or c in '"\'':
            if i > debut:
                yield True, texte[debut:i]
            if texte.startswith('//', i):
                j = texte.find('\n', i)
                j = n if j < 0 else j
            elif texte.startswith('/*', i):
                j = texte.find('*/', i + 2)
                j = n if j < 0 else j + 2
            else:
                j = i + 1
                while j < n and texte[j] != c:
                    j += 2 if texte[j] == '\\' else 1
                j += 1
            yield False, texte[i:j]
            i = debut = j
        else:
            i += 1
    if debut < n:
        yield True, texte[debut:]


def reecrire(texte, adresses, signaler):
    out = []
    for code, m in morceaux(texte):
        if not code:
            out.append(m)
            continue

        def un(x):
            v, suffixe = int(x.group(1), 16), x.group(2)
            avant = m[:x.start()]
            if re.search(r'\bA\(\s*$', avant):   # déjà écrite
                return x.group(0)
            if (v & 0x0FFFFFFF) in adresses:
                if v != (v & 0x0FFFFFFF) or suffixe.lower() not in ('', 'u'):
                    signaler(x.group(0))
                    return x.group(0)
                return 'A(0x%08X%s)' % (v, suffixe.lower())
            return x.group(0)
        out.append(LITTERAL.sub(un, m))
    return ''.join(out)


def main():
    verifier = '--verifier' in sys.argv
    adresses = a_traduire()
    total = 0
    for d in ('source', 'include'):
        dossier = os.path.join(RACINE, 'ds', d)
        for f in sorted(os.listdir(dossier)):
            if not f.endswith(('.c', '.h')) or GENERES.match(f) or f in EXTRAS:
                continue
            p = os.path.join(dossier, f)
            texte = open(p, encoding='utf-8', newline='').read()
            signales = []
            nouveau = reecrire(texte, adresses, signales.append)
            n = len(re.findall(r'\bA\(0x', nouveau)) - len(re.findall(r'\bA\(0x', texte))
            for s in signales:
                print('%s/%s : %s à écrire à la main (bits hauts ou suffixe)' % (d, f, s))
            if n:
                total += n
                print('%s/%s : %d adresses %s' % (d, f, n, 'à écrire A(...)' if verifier else 'écrites A(...)'))
                if not verifier:
                    open(p, 'w', encoding='utf-8', newline='\n').write(nouveau)
    print('%d adresses %s' % (total, 'à écrire A(...)' if verifier else 'écrites A(...)'))
    if verifier and total:
        sys.exit(1)


if __name__ == '__main__':
    main()
