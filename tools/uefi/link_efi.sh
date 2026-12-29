#!/bin/sh
# Link objects into a UEFI application: one -shared -Bsymbolic ELF image laid
# out by src/platform/uefi/uefi.lds, then objcopy'd to PE32+, subsystem 10
# (EFI application). crtbegin/crtend come along for the C++ exception tables.
#   tools/uefi/link_efi.sh <toolchain prefix> <out.efi> <objects and libraries...>
set -eu
TC="$1"; OUT="$2"; shift 2
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
CXX="$TC/bin/x86_64-elf-g++"
BEGIN=$($CXX -print-file-name=crtbeginS.o); [ -f "$BEGIN" ] || BEGIN=$($CXX -print-file-name=crtbegin.o)
END=$($CXX -print-file-name=crtendS.o);     [ -f "$END" ] || END=$($CXX -print-file-name=crtend.o)
# -Wl,-shared as well as -shared: the bare-metal driver spec does not pass
# -shared on to the linker, which then makes no .dynamic and no _DYNAMIC.
$CXX -nostdlib -shared -Wl,-shared -fPIC -Wl,-Bsymbolic -Wl,--no-undefined -Wl,-z,norelro -Wl,-z,noexecstack -Wl,--gc-sections \
  -Wl,-T,"$ROOT/src/platform/uefi/uefi.lds" -Wl,--hash-style=sysv \
  -o "$OUT.so" "$BEGIN" -Wl,--start-group "$@" -lstdc++ -lm -lc -lgcc -Wl,--end-group "$END"
"$TC/bin/x86_64-elf-objcopy" -j .text -j .reloc -j .eh_frame -j .gcc_except_table -j .data \
  -j .dynamic -j .dynsym -j .rela.dyn -j .rela.plt --target=efi-app-x86_64 --subsystem=10 "$OUT.so" "$OUT"
