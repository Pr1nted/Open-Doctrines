/* The image relocating itself, before anything else runs (crt0.S).
 *
 * The game is linked as a -shared -Bsymbolic ELF object based at 0, so every
 * pointer stored in its data is one of three kinds of RELA entry:
 *
 *   R_X86_64_RELATIVE    base + addend
 *   R_X86_64_64,
 *   R_X86_64_GLOB_DAT,
 *   R_X86_64_JUMP_SLOT   a symbol: base + its value + addend, or 0 when the
 *                        symbol is undefined (a weak reference to something
 *                        nothing provides, which the code tests for null)
 *
 * Compiled with -mgeneral-regs-only and nothing global is touched: this runs
 * before the GOT holds real addresses. Returns 0, or -1 on a relocation type
 * the image should never contain (the entry point then refuses to start). */
#include <stdint.h>

#define DT_NULL    0
#define DT_SYMTAB  6
#define DT_RELA    7
#define DT_RELASZ  8
#define DT_RELAENT 9
#define DT_PLTRELSZ 2
#define DT_JMPREL  23

#define R_X86_64_NONE      0
#define R_X86_64_64        1
#define R_X86_64_GLOB_DAT  6
#define R_X86_64_JUMP_SLOT 7
#define R_X86_64_RELATIVE  8

typedef struct { int64_t d_tag; uint64_t d_val; } Elf64_Dyn;
typedef struct { uint64_t r_offset, r_info; int64_t r_addend; } Elf64_Rela;
typedef struct { uint32_t st_name; uint8_t st_info, st_other; uint16_t st_shndx; uint64_t st_value, st_size; } Elf64_Sym;

static int od_apply(uintptr_t base, const Elf64_Rela* rela, uint64_t size, uint64_t ent, const Elf64_Sym* syms)
{
    if (!rela) return 0;
    for (uint64_t off = 0; off + ent <= size; off += ent) {
        const Elf64_Rela* r = (const Elf64_Rela*)((const char*)rela + off);
        uint64_t* where = (uint64_t*)(base + r->r_offset);
        uint32_t type = (uint32_t)r->r_info;
        uint32_t sym = (uint32_t)(r->r_info >> 32);
        switch (type) {
        case R_X86_64_NONE: break;
        case R_X86_64_RELATIVE: *where = base + r->r_addend; break;
        case R_X86_64_64:
        case R_X86_64_GLOB_DAT:
        case R_X86_64_JUMP_SLOT: {
            const Elf64_Sym* s = syms ? &syms[sym] : 0;
            if (!s || s->st_shndx == 0) *where = 0;
            else *where = base + s->st_value + (type == R_X86_64_64 ? r->r_addend : 0);
            break;
        }
        default: return -1;
        }
    }
    return 0;
}

int od_uefi_relocate(uintptr_t base, const Elf64_Dyn* dyn)
{
    const Elf64_Rela* rela = 0;
    const Elf64_Rela* plt = 0;
    const Elf64_Sym* syms = 0;
    uint64_t size = 0, pltsize = 0, ent = sizeof(Elf64_Rela);
    for (; dyn->d_tag != DT_NULL; ++dyn) {
        switch (dyn->d_tag) {
        case DT_RELA:     rela = (const Elf64_Rela*)(base + dyn->d_val); break;
        case DT_RELASZ:   size = dyn->d_val; break;
        case DT_RELAENT:  ent = dyn->d_val; break;
        case DT_JMPREL:   plt = (const Elf64_Rela*)(base + dyn->d_val); break;
        case DT_PLTRELSZ: pltsize = dyn->d_val; break;
        case DT_SYMTAB:   syms = (const Elf64_Sym*)(base + dyn->d_val); break;
        }
    }
    if (od_apply(base, rela, size, ent, syms) != 0) return -1;
    return od_apply(base, plt, pltsize, sizeof(Elf64_Rela), syms);
}
