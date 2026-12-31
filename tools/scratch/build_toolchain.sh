#!/bin/sh
# Build the toolchain and Linux image for Open Doctrines in Scratch: the
# machine "Linux on Scratch" emulates is cnlohr's mini-rv32ima (RV32IMA, no
# MMU, no FPU, 64 MiB), and its programs are bFLT, linked against uClibc-ng.
# This is mini-rv32ima's own Buildroot setup with what the game needs added:
#
#   C++ (libstdc++) and wide characters   the game is C++ and uses both
#   inittab on ttyS0, not console         a shell on /dev/console has no
#                                         controlling terminal, so Ctrl-C
#                                         reached nothing (tested in TurboWarp)
#
# Runs on Linux only (Buildroot refuses a case-insensitive filesystem, which
# rules out a macOS checkout). From a Mac:
#
#   docker volume create od-rv32
#   docker run --rm -v od-rv32:/work -v "$PWD":/src:ro debian:bookworm \
#       sh /src/tools/scratch/build_toolchain.sh /work
#
# The toolchain lands in <work>/buildroot/output/host (riscv32-buildroot-
# linux-uclibc-*), the kernel with its initramfs in output/images/Image.
# About an hour the first time.
set -eu
WORK="${1:-/work}"
SRC=$(cd "$(dirname "$0")/../.." && pwd)
# The pair the image in "Linux on Scratch" was built from (its kernel says
# Linux 6.1.14, GCC 12.2, Buildroot -g61a3fe7e, uClibc 1.0.42). Later
# mini-rv32ima moved to 6.8-rc1 and uClibc 1.0.44, which does not build for
# 32-bit RISC-V (its 64-bit-time-only system calls).
MINI_REV=3207287            # cnlohr/mini-rv32ima, the configs (2023-03-28)
BR_REV=61a3fe7ec37b99df8905e9b0a27c1218c3a15e08   # cnlohr/buildroot (2023-03-25)
JOBS=$(nproc 2>/dev/null || echo 4)

if command -v apt-get >/dev/null 2>&1 && [ "$(id -u)" = 0 ]; then
    apt-get update -qq
    DEBIAN_FRONTEND=noninteractive apt-get install -y -qq build-essential git wget \
        cpio unzip rsync bc file python3 libncurses-dev perl ca-certificates which \
        device-tree-compiler > /dev/null
fi

mkdir -p "$WORK"
cd "$WORK"
[ -d mini-rv32ima ] || git clone -q https://github.com/cnlohr/mini-rv32ima.git
git -C mini-rv32ima checkout -q "$MINI_REV"
[ -d buildroot ] || git clone -q --filter=blob:none https://github.com/cnlohr/buildroot
git -C buildroot checkout -q "$BR_REV"

C=mini-rv32ima/configs
cp "$C/custom_kernel_config" buildroot/kernel_config
cp "$C/busybox_config"       buildroot/busybox_config
# Later revisions add a uClibc config of their own; this one uses Buildroot's.
if [ -f "$C/uclibc_config" ]; then
    cp "$C/uclibc_config" buildroot/uclibc_config
    cp "$C/uclibc_config" buildroot/uclibc_config_extra
fi
cp "$C/buildroot_config"     buildroot/.config

# What the game needs on top. Each line replaces the option's "is not set"
# form or its old value, then olddefconfig settles what follows from it.
setin() {  # FILE NAME VALUE
    grep -v -F -x "# $2 is not set" "$1" | grep -v -F "$2=" > "$1.new" || true
    echo "$2=$3" >> "$1.new"
    mv "$1.new" "$1"
}
setopt() { setin buildroot/.config "$@"; }
# The kernel runs gzip-compressed programs: the game is 9.4 MB as a program
# and about 3 MB compressed, and a downloaded file lives in RAM.
setin buildroot/kernel_config CONFIG_BINFMT_ZFLAT y
setopt BR2_TOOLCHAIN_BUILDROOT_CXX y
setopt BR2_TOOLCHAIN_BUILDROOT_WCHAR y
setopt BR2_ROOTFS_OVERLAY "\"$WORK/overlay\""
# Patches, in two folders. The configuration's own comes first and must stay:
# it is what makes Linux build without an MMU on RV32 at all (stock 6.1 has
# RV32I select MMU), and it changes a header uClibc is compiled against. Ours
# (tools/scratch/patches): elf2flt 2021.08 learns to skip the RISC-V
# relocations the linker has already resolved (C++ exception tables), and the
# kernel can hand out 16 MB blocks, since a no-MMU program's code is one
# contiguous allocation and the game's is 7 MB. A patch added to an existing
# build is applied only after `make <package>-dirclean`.
setopt BR2_GLOBAL_PATCH_DIR "\"board/qemu/riscv32-virt/nommu/patches $SRC/tools/scratch/patches\""

# The root filesystem's additions: the inittab, and later the installer.
rm -rf overlay
mkdir -p overlay/etc
cp "$C/rootfsoverlay/etc/inittab" overlay/etc/inittab 2>/dev/null || \
    cp buildroot/package/busybox/inittab overlay/etc/inittab
while IFS= read -r line; do
    case "$line" in
        console::respawn:*) echo "ttyS0::respawn:${line#console::respawn:}" ;;
        *) printf '%s\n' "$line" ;;
    esac
done < overlay/etc/inittab > overlay/etc/inittab.new
mv overlay/etc/inittab.new overlay/etc/inittab
grep -F -q "ttyS0::respawn:" overlay/etc/inittab || \
    echo "ttyS0::respawn:/bin/login -f root" >> overlay/etc/inittab
[ -d "$SRC/tools/scratch/overlay" ] && cp -a "$SRC/tools/scratch/overlay/." overlay/

make -C buildroot olddefconfig > /dev/null
grep -F -e "BR2_TOOLCHAIN_BUILDROOT_CXX=" -e "BR2_TOOLCHAIN_BUILDROOT_WCHAR=" -e "BR2_ROOTFS_OVERLAY=" buildroot/.config
make -C buildroot -j"$JOBS"

# odget, built with the toolchain just made, into the image; then the image
# again, so its initramfs carries it.
H=buildroot/output/host/bin/riscv32-buildroot-linux-uclibc-
mkdir -p overlay/usr/bin
"${H}gcc" -Os -Wall -fPIC -Wl,-elf2flt=-r -o overlay/usr/bin/odget "$SRC/tools/scratch/odget.c"
make -C buildroot -j"$JOBS"
ls -l buildroot/output/images/Image buildroot/output/host/bin/riscv32-buildroot-linux-uclibc-g++
