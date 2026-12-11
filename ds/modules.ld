/* Module de code traduit : lié à l'adresse ZONE (--defsym), sans .data ni .bss. Table d'entrées en tête. docs/modules_a_la_demande.md */
ENTRY(module_entrees)
SECTIONS
{
	. = ZONE;
	.module : {
		KEEP(*(.modtable))
		*(.text .text.* .rodata .rodata.* .glue_7 .glue_7t .vfp11_veneer .v4_bx)
		. = ALIGN(4);
	}
	.donnees_interdites : { *(.data .data.* .bss .bss.* COMMON .init_array) }
	/DISCARD/ : { *(.comment .note* .ARM.* .debug* .eh_frame*) }
}
ASSERT(SIZEOF(.donnees_interdites) == 0, "module : variables interdites (.data/.bss)")
