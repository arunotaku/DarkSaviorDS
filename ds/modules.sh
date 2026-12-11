#!/bin/bash
# Compile les modules de code (ds/modules/m<n>.c) et les lie à l'adresse de leur zone dans l'ELF principal déjà lié :
# usage : modules.sh <dossier de travail avec source/ include/ modules/ DarkSaviorDS.elf> <dossier de sortie .bin>
# Zones : titre = tampon de salle (salle_tampon), salle = module_zone_salle. docs/modules_a_la_demande.md
# Modules en parallèle ; l'objet d'un module n'est refait que si son source, un en-tête ou ce script a changé ; la liaison
# est toujours refaite (les adresses de l'ELF changent avec le code).
set -e
T="$1"; OUT="$2"
export DEVKITPRO="${DEVKITPRO:-/opt/devkitpro}"
export DEVKITARM="$DEVKITPRO/devkitARM"
export PATH="$DEVKITARM/bin:$PATH"
LIBNDS="${LIBNDS:-$DEVKITPRO/libnds}"
ELF="$T/DarkSaviorDS.elf"
adr() { arm-none-eabi-nm "$ELF" | awk -v s="$1" '$3==s {print "0x"$1}'; }
ZT=$(adr salle_tampon); ZS=$(adr module_zone_salle)
MAX_SALLE=$(awk '$2=="MODULE_ZONE_SALLE_TAILLE" {print $3}' "$T/include/modules.h")   # taille de module_zone_salle (modules.h)
[ -n "$ZT" ] && [ -n "$ZS" ] || { echo "zones de modules introuvables dans l'ELF"; exit 1; }
mkdir -p "$OUT" "$T/build_modules"
rm -f "$T"/build_modules/*.txt "$T"/build_modules/*.echec "$T"/build_modules/*.elf

un_module() {   # n zone
	local n="$1" zone="$2" Z="$ZS" o="$T/build_modules/m$1.o" bin taille
	[ "$zone" = titre ] && Z=$ZT
	bin="$OUT/$(printf 'm%03d' "$n").bin"
	if [ ! -f "$o" ] || [ -n "$(find "$T/modules/m$n.c" "$T/include" "$T/modules.sh" -newer "$o" -print -quit)" ]; then
		arm-none-eabi-gcc -march=armv5te -mtune=arm946e-s -mthumb -O2 -g0 -ffunction-sections -fdata-sections -DARM9 $DIAG \
			-I"$T/include" -I"$LIBNDS/include" -c "$T/modules/m$n.c" -o "$o"
	fi
	arm-none-eabi-gcc -march=armv5te -mtune=arm946e-s -mthumb -nostdlib -nostartfiles -Wl,--gc-sections -Wl,-T,"$T/modules.ld" \
		-Wl,--defsym,ZONE=$Z -Wl,--just-symbols="$ELF" "$o" -o "$T/build_modules/m$n.elf"
	arm-none-eabi-objcopy -O binary "$T/build_modules/m$n.elf" "$bin"
	taille=$(stat -c %s "$bin")
	[ "$zone" = salle ] && [ "$taille" -gt "$MAX_SALLE" ] && { echo "module $n : $taille octets > zone salle $MAX_SALLE"; return 1; }
	echo "module $n ($zone @ $Z) : $taille octets"
}

N="$(nproc 2>/dev/null || echo 2)"
ORDRE=()
while read -r n zone; do
	ORDRE+=("$n")
	while [ "$(jobs -r | wc -l)" -ge "$N" ]; do wait -n || true; done
	( set +e; ( set -e; un_module "$n" "$zone" ) > "$T/build_modules/m$n.txt" 2>&1; [ $? = 0 ] || touch "$T/build_modules/m$n.echec" ) < /dev/null &
done < "$T/modules/liste.txt"
wait
echec=0
for n in "${ORDRE[@]}"; do
	cat "$T/build_modules/m$n.txt"
	[ -f "$T/build_modules/m$n.echec" ] && echec=1
done
exit $echec
