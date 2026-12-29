#!/bin/sh
# Build tests/uefi/smoke.cpp with the UEFI toolchain, boot it in QEMU on OVMF
# and report what it printed. The runtime under the game, checked on its own.
#   tools/uefi/smoke.sh <toolchain prefix> <OVMF code .fd> [work dir]
set -eu
TC="${1:?toolchain prefix (tools/uefi/build_toolchain.sh)}"
OVMF="${2:?OVMF firmware, e.g. /usr/share/OVMF/OVMF_CODE.fd}"
W="${3:-build-uefi-smoke}"
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
P="$ROOT/src/platform/uefi"
CC="$TC/bin/x86_64-elf-gcc"; CXX="$TC/bin/x86_64-elf-g++"
FL="-O2 -g -fPIC -mno-red-zone -fno-stack-protector -ffunction-sections -fdata-sections -I$P"
mkdir -p "$W/esp/EFI/BOOT"
$CC  $FL -c "$P/crt0.S" -o "$W/crt0.o"
$CC  $FL -mgeneral-regs-only -c "$P/reloc.c" -o "$W/reloc.o"
$CC  $FL -std=gnu11 -c "$P/entry.c" -o "$W/entry.o"
$CC  $FL -std=gnu11 -c "$P/syscalls.c" -o "$W/syscalls.o"
$CXX $FL -std=c++20 -c "$ROOT/tests/uefi/smoke.cpp" -o "$W/smoke.o"
"$ROOT/tools/uefi/link_efi.sh" "$TC" "$W/smoke.efi" "$W/crt0.o" "$W/reloc.o" "$W/entry.o" "$W/syscalls.o" "$W/smoke.o"
cp "$W/smoke.efi" "$W/esp/EFI/BOOT/BOOTX64.EFI"
rm -f "$W/serial.log"
# Two minutes at most; macOS has no timeout(1), so a watchdog kills it.
qemu-system-x86_64 -machine q35 -m 2048 -nographic -no-reboot \
  -drive if=pflash,format=raw,readonly=on,file="$OVMF" \
  -drive format=raw,file=fat:rw:"$W/esp" -net none \
  -serial file:"$W/serial.log" -monitor none > /dev/null 2>&1 &
qpid=$!
( sleep 120; kill $qpid 2>/dev/null ) &
wpid=$!
wait $qpid 2>/dev/null || true
kill $wpid 2>/dev/null || true
tr -d '\r' < "$W/serial.log" | grep -F "UEFI-SMOKE" || { echo "no UEFI-SMOKE output; serial log:"; tail -c 2000 "$W/serial.log"; exit 1; }
tr -d '\r' < "$W/serial.log" | grep -F -q "UEFI-SMOKE done PASS"
