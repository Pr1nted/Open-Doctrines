#!/bin/sh
# Boot the UEFI build in QEMU on OVMF and have it play turns of 1939 with no
# one at the keyboard: the same check DOS, RTEMS and the other systems pass.
#
#   tools/uefi/play.sh <OpenDoctrines.efi> <OVMF code .fd> [work dir] [turns]
#
# Firmware boots the image with no arguments, so the game is not put where
# firmware looks first (EFI/BOOT/BOOTX64.EFI). With nothing there, OVMF falls
# through to its built-in UEFI Shell -- or OD_UEFI_SHELL names a Shell .efi to
# put there instead -- which runs startup.nsh from the volume:
# the command line, then the game's exit status echoed to the serial port,
# then a power-off. The game's own output goes to od.log on the volume (the
# console is the screen once graphics start), read back from the image after.
#
# A real FAT32 image rather than QEMU's fat:rw: folder: that driver loses
# writes, and the save and the log are what is checked.
set -eu
EFI="${1:?OpenDoctrines.efi}"
OVMF="${2:?OVMF firmware with the UEFI Shell, e.g. /usr/share/OVMF/OVMF_CODE_4M.fd}"
W="${3:-build-uefi-play}"
TURNS="${4:-3}"
ROOT=$(cd "$(dirname "$0")/../.." && pwd)

rm -rf "$W" && mkdir -p "$W/esp"
cp "$EFI" "$W/esp/OD.EFI"
# Firmware without a Shell of its own (Ubuntu's OVMF has none): the Shell as
# an application, where firmware looks first, and it runs startup.nsh.
if [ -n "${OD_UEFI_SHELL:-}" ]; then
    mkdir -p "$W/esp/EFI/BOOT"
    cp "$OD_UEFI_SHELL" "$W/esp/EFI/BOOT/BOOTX64.EFI"
fi
rsync -a --exclude 'saves/*' --exclude 'ai/model.w*.bin' \
      --exclude 'ai/model.local.bin' --exclude '.DS_Store' \
      "$ROOT/data/" "$W/esp/data/"
mkdir -p "$W/esp/data/saves"
printf 'fs0:\r\nOD.EFI --simulate data/STDmaps/1939.odmap %s UefiCheck\r\necho OD-EXIT %%lasterror%%\r\nreset -s\r\n' \
  "$TURNS" > "$W/esp/startup.nsh"

kb=$(du -sk "$W/esp" | awk '{print $1}')
mb=$(( kb * 5 / 4 / 1024 + 64 ))
IMG="$W/od.img"
if command -v hdiutil >/dev/null 2>&1; then
    hdiutil create -quiet -size "${mb}m" -fs "MS-DOS FAT32" -layout NONE \
        -volname ODUEFI -format UDTO -srcfolder "$W/esp" "$IMG"
    mv "$IMG.cdr" "$IMG"
else
    dd if=/dev/zero of="$IMG" bs=1M count=0 seek="$mb" 2>/dev/null
    mkfs.vfat -F 32 -n ODUEFI "$IMG" >/dev/null
    MTOOLS_SKIP_CHECK=1 mcopy -s -i "$IMG" "$W/esp/"* ::/
fi

ACCEL=""
[ -w /dev/kvm ] && ACCEL="-accel kvm -cpu host"
# Forty minutes at most; macOS has no timeout(1), so a watchdog kills it.
qemu-system-x86_64 -machine q35 $ACCEL -m 4096 -nographic -no-reboot \
  -drive if=pflash,format=raw,readonly=on,file="$OVMF" \
  -drive format=raw,file="$IMG" -net none \
  -serial file:"$W/serial.log" -monitor none > /dev/null 2>&1 &
qpid=$!
( sleep 2400; kill $qpid 2>/dev/null ) > /dev/null 2>&1 &
wpid=$!
wait $qpid 2>/dev/null || true
pkill -P $wpid sleep 2>/dev/null || true
kill $wpid 2>/dev/null || true

# The log and the save, out of the image.
if command -v hdiutil >/dev/null 2>&1; then
    m=$(hdiutil attach -imagekey diskimage-class=CRawDiskImage -nobrowse -readonly "$IMG" | awk '{print $NF}' | tail -1)
    cp "$m/od.log" "$W/od.log" 2>/dev/null || true
    cp "$m/data/saves/UefiCheck.odsv" "$W/" 2>/dev/null || true
    hdiutil detach -quiet "$m"
else
    MTOOLS_SKIP_CHECK=1 mcopy -n -i "$IMG" ::od.log "$W/od.log" 2>/dev/null || true
    MTOOLS_SKIP_CHECK=1 mcopy -n -i "$IMG" ::data/saves/UefiCheck.odsv "$W/" 2>/dev/null || true
fi

tr -d '\r' < "$W/serial.log" > "$W/serial.txt" || true
fail() {
    echo "play.sh: $1"
    echo "--- serial (tail)"; tail -c 3000 "$W/serial.txt" 2>/dev/null || true
    echo "--- od.log (tail)"; tail -40 "$W/od.log" 2>/dev/null || true
    exit 1
}
grep -a -F -q "UEFI Interactive Shell" "$W/serial.txt" || fail "the firmware has no UEFI Shell to run startup.nsh"
grep -a -F -q "OD-EXIT 0x0" "$W/serial.txt" || fail "the game did not exit with status 0"
grep -a -F "[SIM] turn $TURNS/$TURNS" "$W/od.log" || fail "the game did not finish $TURNS turns"
[ -s "$W/UefiCheck.odsv" ] || fail "no save was written"
ls -l "$W/UefiCheck.odsv"
echo "play.sh: PASS"
