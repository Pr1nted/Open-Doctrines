/* Linker script for the UEFI port. The game is linked as one position-
 * independent ELF shared object based at 0, with every section at a page
 * boundary, then converted to a PE32+ EFI application by objcopy
 * (cmake/uefi/efi_image.cmake). The firmware loads it at whatever address it
 * likes; crt0.S applies the image's own RELA relocations before anything
 * else runs, so the PE .reloc section is a placeholder the loader accepts.
 *
 * .bss is folded into .data so it is in the file, zeroed, and the PE image
 * carries no uninitialised section a loader might not clear. */
OUTPUT_FORMAT("elf64-x86-64")
OUTPUT_ARCH(i386:x86-64)
ENTRY(_start)
SECTIONS
{
    . = 0;
    ImageBase = .;
    .hash : { *(.hash) }
    .gnu.hash : { *(.gnu.hash) }

    . = ALIGN(4096);
    .text : {
        _text = .;
        *(.text.unlikely .text.unlikely.*)
        *(.text .text.* .gnu.linkonce.t.*)
        *(.plt) *(.plt.*) *(.iplt)
        . = ALIGN(16);
    }
    _etext = .;

    . = ALIGN(4096);
    .reloc : { KEEP(*(.reloc)) }     /* KEEP: nothing refers to it, and --gc-sections would drop it */

    . = ALIGN(4096);
    .eh_frame : {
        KEEP(*(.eh_frame))
        KEEP(*(.eh_frame.*))
    }
    .gcc_except_table : { *(.gcc_except_table .gcc_except_table.*) }

    . = ALIGN(4096);
    .data : {
        _data = .;
        *(.rodata .rodata.* .gnu.linkonce.r.*)
        . = ALIGN(16);
        __preinit_array_start = .;
        KEEP(*(.preinit_array))
        __preinit_array_end = .;
        __init_array_start = .;
        /* .init_array only. .ctors is the older scheme, which GCC 14 does not
         * emit; crtbegin still brackets it with a -1 marker and crtend with a
         * 0, and an array that took those would call address -1. */
        KEEP(*(SORT_BY_INIT_PRIORITY(.init_array.*)))
        KEEP(*(.init_array))
        __init_array_end = .;
        __fini_array_start = .;
        KEEP(*(SORT_BY_INIT_PRIORITY(.fini_array.*)))
        KEEP(*(.fini_array))
        KEEP(*(.ctors .ctors.* .dtors .dtors.*))
        __fini_array_end = .;
        *(.got.plt) *(.got)
        *(.data .data.* .gnu.linkonce.d.*)
        *(.data.rel.ro .data.rel.ro.*)
        *(.sdata)
        . = ALIGN(16);
        __bss_start = .;
        *(.sbss) *(.scommon) *(.dynbss)
        *(.bss .bss.* .gnu.linkonce.b.*)
        *(COMMON)
        . = ALIGN(16);
        _end = .;
    }

    . = ALIGN(4096);
    .dynamic : { *(.dynamic) }
    . = ALIGN(4096);
    /* Named as the linker names its own, so it fills these rather than
     * making orphans of them somewhere objcopy is not told to look: the
     * image's relocations (DT_RELA) and the PLT's (DT_JMPREL), which
     * reloc.c walks both of. */
    .rela.dyn : {
        *(.rela.init) *(.rela.text .rela.text.*) *(.rela.fini)
        *(.rela.rodata .rela.rodata.*)
        *(.rela.data .rela.data.*) *(.rela.data.rel.ro .rela.data.rel.ro.*)
        *(.rela.got) *(.rela.bss .rela.bss.*)
        *(.rela.init_array) *(.rela.fini_array)
        *(.rela.eh_frame) *(.rela.gcc_except_table)
        *(.rela.dyn)
    }
    . = ALIGN(16);
    .rela.plt : { *(.rela.plt) *(.rela.iplt) }
    . = ALIGN(4096);
    .dynsym : { *(.dynsym) }
    . = ALIGN(4096);
    .dynstr : { *(.dynstr) }
    . = ALIGN(4096);

    /DISCARD/ : {
        *(.comment) *(.note.GNU-stack) *(.note.gnu.build-id)
        *(.interp) *(.gnu.version*)
    }
}
