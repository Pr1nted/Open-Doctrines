#!/bin/sh
# Lay out an EFI system partition for the UEFI build, and a FAT32 disk image
# of it that QEMU, a USB stick or a VM can boot.
#
#   tools/uefi/package.sh build-uefi/OpenDoctrines.efi out/
#     -> out/esp/EFI/BOOT/BOOTX64.EFI       the game, where firmware looks first
#        out/esp/EFI/BOOT/data/             its data, beside it (the image's
#                                           folder is its working directory)
#        out/OpenDoctrines-uefi.img         the same as a raw FAT32 image
#
# The image is a whole-disk ("superfloppy") FAT32 volume, no partition table:
# OVMF and most PC firmware read one from a USB stick, and dd writes it as is.
# A real disk with a GPT and an ESP is what an installer would make; this is
# for trying the game.
set -eu
EFI=$1
OUT=$2
HERE=$(cd "$(dirname "$0")/../.." && pwd)
[ -f "$EFI" ] || { echo "package.sh: no $EFI" >&2; exit 1; }

rm -rf "$OUT/esp"
mkdir -p "$OUT/esp/EFI/BOOT"
cp "$EFI" "$OUT/esp/EFI/BOOT/BOOTX64.EFI"
# The data the game reads, without what a build leaves in data/ (saves of a
# developer's own, the AI's training scratch). Same exclusions as the DOS zip.
rsync -a --exclude 'saves/*.odsv.tmp' --exclude 'ai/model.w*.bin' \
      --exclude 'ai/model.local.bin' --exclude '.DS_Store' \
      "$HERE/data/" "$OUT/esp/EFI/BOOT/data/"
cp "$HERE/packaging/uefi/UEFI.TXT" "$OUT/esp/" 2>/dev/null || true

# Size: the files, a quarter again for saves and FAT's own tables, and never
# below the 64 MiB FAT32 wants.
kb=$(du -sk "$OUT/esp" | awk '{print $1}')
mb=$(( kb * 5 / 4 / 1024 + 32 ))
[ "$mb" -lt 64 ] && mb=64
IMG="$OUT/OpenDoctrines-uefi.img"
rm -f "$IMG" "$IMG.cdr"

if command -v hdiutil >/dev/null 2>&1; then
    # macOS: UDTO is a raw image (hdiutil names it .cdr).
    hdiutil create -quiet -size "${mb}m" -fs "MS-DOS FAT32" -layout NONE \
        -volname ODUEFI -format UDTO -srcfolder "$OUT/esp" "$IMG"
    mv "$IMG.cdr" "$IMG"
else
    # Linux: mkfs.vfat (dosfstools) and mcopy (mtools).
    dd if=/dev/zero of="$IMG" bs=1M count=0 seek="$mb" 2>/dev/null
    mkfs.vfat -F 32 -n ODUEFI "$IMG" >/dev/null
    MTOOLS_SKIP_CHECK=1 mcopy -s -i "$IMG" "$OUT/esp/"* ::/
fi
echo "package.sh: $IMG (${mb} MiB)"
