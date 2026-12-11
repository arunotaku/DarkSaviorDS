// Remplaçants légers de quelques fonctions de la libc (docs/ram.md).
// Le jeu n'en a besoin que pour les lignes de diagnostic de l'écran du bas (console libnds). Les versions de newlib tiraient
// ~75 Ko de code et de tables (vfiprintf/svfiprintf, svfiscanf, tables Unicode de iswspace, locale, déroulage C++ de libgcc).
// Même rendu à l'écran : le texte passe toujours par stdout et la console libnds ; seuls les formats utilisés sont gérés.
//   iprintf / viprintf : %d %i %u %x %X %s %c %p %%, drapeaux '-' et '0', largeur, modificateurs l/h ignorés (int = long ici).
//   siscanf : ce dont la console libnds se sert pour ses séquences \x1b[ ("[%dA", "[%d;%df", "[%d;%dm") : %d %u %x %c %%,
//   littéraux, blancs ; même valeur de retour que la libc (nombre de conversions, EOF si l'entrée finit avant la 1re).
#include <stdarg.h>
#include <stdio.h>
#include <stdbool.h>

static int formater(char *d, int taille, const char *f, va_list ap) {
	int n = 0;
#define MET(ch) do { if (n < taille - 1) d[n] = (ch); n++; } while (0)
	for (; *f; f++) {
		if (*f != '%') { MET(*f); continue; }
		f++;
		bool gauche = false, zero = false;
		for (;; f++) {
			if (*f == '-') gauche = true;
			else if (*f == '0') zero = true;
			else break;
		}
		int largeur = 0;
		if (*f == '*') { largeur = va_arg(ap, int); f++; }
		else while (*f >= '0' && *f <= '9') largeur = largeur * 10 + (*f++ - '0');
		while (*f == 'l' || *f == 'h') f++;
		char tmp[12];
		const char *s = tmp;
		int lg = 0;
		bool neg = false;
		switch (*f) {
		case 'd': case 'i': {
			int v = va_arg(ap, int);
			unsigned u = v < 0 ? 0u - (unsigned)v : (unsigned)v;
			neg = v < 0;
			do { tmp[sizeof tmp - 1 - lg++] = (char)('0' + u % 10); u /= 10; } while (u);
			s = tmp + sizeof tmp - lg;
			break;
		}
		case 'u': case 'x': case 'X': case 'p': {
			unsigned u = *f == 'p' ? (unsigned)va_arg(ap, void *) : va_arg(ap, unsigned);
			unsigned base = *f == 'u' ? 10 : 16;
			const char *ch = *f == 'X' ? "0123456789ABCDEF" : "0123456789abcdef";
			do { tmp[sizeof tmp - 1 - lg++] = ch[u % base]; u /= base; } while (u);
			s = tmp + sizeof tmp - lg;
			break;
		}
		case 's':
			s = va_arg(ap, const char *);
			if (!s) s = "(null)";
			while (s[lg]) lg++;
			zero = false;
			break;
		case 'c':
			tmp[0] = (char)va_arg(ap, int);
			lg = 1;
			zero = false;
			break;
		case '%':
			MET('%');
			continue;
		case 0:
			f--;
			continue;
		default:
			MET('%'); MET(*f);
			continue;
		}
		int bourre = largeur - lg - (neg ? 1 : 0);
		if (gauche) zero = false;
		if (neg && zero) MET('-');
		if (!gauche) while (bourre-- > 0) MET(zero ? '0' : ' ');
		if (neg && !zero) MET('-');
		for (int i = 0; i < lg; i++) MET(s[i]);
		if (gauche) while (bourre-- > 0) MET(' ');
	}
#undef MET
	if (taille > 0) d[n < taille ? n : taille - 1] = 0;
	return n;
}

int viprintf(const char *f, va_list ap) {
	char b[256];
	int n = formater(b, sizeof b, f, ap);
	fwrite(b, 1, n < (int)sizeof b ? n : (int)sizeof b - 1, stdout);
	return n;
}

int iprintf(const char *f, ...) {
	va_list ap;
	va_start(ap, f);
	int n = viprintf(f, ap);
	va_end(ap);
	return n;
}

static bool blanc(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v'; }

int siscanf(const char *s, const char *f, ...) {
	va_list ap;
	va_start(ap, f);
	int nb = 0;
	bool fin = false;   // entrée épuisée (EOF si aucune conversion faite)
	for (; *f; f++) {
		if (blanc(*f)) { while (blanc(*s)) s++; continue; }
		if (*f != '%' || f[1] == '%') {
			if (*f == '%') f++;
			if (!*s) { fin = true; break; }
			if (*s != *f) break;
			s++;
			continue;
		}
		f++;
		while (*f == 'l' || *f == 'h') f++;
		if (*f == 'c') {
			if (!*s) { fin = true; break; }
			*va_arg(ap, char *) = *s++;
			nb++;
			continue;
		}
		if (*f != 'd' && *f != 'i' && *f != 'u' && *f != 'x') break;
		while (blanc(*s)) s++;
		if (!*s) { fin = true; break; }
		bool neg = false;
		const char *p = s;
		if (*p == '-' || *p == '+') neg = *p++ == '-';
		unsigned base = *f == 'x' ? 16 : 10, v = 0;
		int chiffres = 0;
		for (;; p++, chiffres++) {
			unsigned c = *p >= '0' && *p <= '9' ? (unsigned)(*p - '0')
			           : base == 16 && *p >= 'a' && *p <= 'f' ? (unsigned)(*p - 'a' + 10)
			           : base == 16 && *p >= 'A' && *p <= 'F' ? (unsigned)(*p - 'A' + 10) : 99u;
			if (c >= base) break;
			v = v * base + c;
		}
		if (!chiffres) break;
		s = p;
		*va_arg(ap, int *) = neg ? -(int)v : (int)v;
		nb++;
	}
	va_end(ap);
	return nb == 0 && fin ? EOF : nb;
}

// setjmp de newlib porte une table de déroulage qui cite __aeabi_unwind_cpp_pr0 : ce seul renvoi tirait tout le déroulage
// d'exceptions de libgcc (unwind-arm, pr-support, abort, signal : ~35 Ko). Aucun code du projet ne lève d'exception (C seul).
void __aeabi_unwind_cpp_pr0(void) {}
void __aeabi_unwind_cpp_pr1(void) {}
void __aeabi_unwind_cpp_pr2(void) {}
