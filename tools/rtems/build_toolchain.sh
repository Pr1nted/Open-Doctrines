#!/bin/sh
# Build the RTEMS 6.1 tools and the ZynqMP QEMU BSP into one prefix, for
# cmake/rtems/rtems.toolchain.cmake.
#
#   tools/rtems/build_toolchain.sh [prefix]      (default ~/opt/od-rtems)
#
# The RTEMS Source Builder's aarch64 set, without GDB: nothing here debugs
# on target, and GDB 15.2 does not build on current macOS. Then the kernel and
# BSP, with POSIX on and 2 GiB of RAM rather than the board's default 1 GiB
# (docs/rtems.md). Takes the better part of an hour.
set -eu
PREFIX=${1:-$HOME/opt/od-rtems}
WORK=${OD_RTEMS_WORK:-$PWD/rtems-work}
VER=6.1
URL=https://ftp.rtems.org/pub/rtems/releases/6/$VER/sources
mkdir -p "$WORK" && cd "$WORK"

for f in rtems-source-builder-$VER.tar.xz rtems-$VER.tar.xz sha512sum.txt; do
    [ -f "$f" ] || curl -fsSLO "$URL/$f"
done
for f in rtems-source-builder-$VER.tar.xz rtems-$VER.tar.xz; do
    want=$(grep -F " $f" sha512sum.txt | head -1 | awk '{print $1}')
    got=$( (sha512sum "$f" 2>/dev/null || shasum -a 512 "$f") | awk '{print $1}')
    [ "$want" = "$got" ] || { echo "checksum mismatch: $f" >&2; exit 1; }
    tar xf "$f"
done

# The RSB's scripts start with "env python".
mkdir -p shim
command -v python >/dev/null || ln -sf "$(command -v python3)" shim/python
PATH=$PWD/shim:$PATH; export PATH

# On macOS, the zlib bundled in binutils defines fdopen() away as NULL for
# "TARGET_OS_MAC", which current SDKs then fail to declare. Defining fdopen as
# itself makes zutil.h's #ifndef skip that.
python3 - rtems-source-builder-$VER/source-builder/sb/darwin.py <<'PY'
import sys
p = sys.argv[1]; s = open(p).read()
a = "-O2 -pipe -fbracket-depth=1024'"
if "-Dfdopen=fdopen" not in s and a in s:
    open(p, "w").write(s.replace(a, "-O2 -pipe -fbracket-depth=1024 -Dfdopen=fdopen'"))
PY

# The aarch64 set, without its GDB line.
cfg=rtems-source-builder-$VER/rtems/config
mkdir -p $cfg/od
{ grep -v -F "%include 6/rtems-default.bset" $cfg/6/rtems-aarch64.bset
  grep -v -F "tools/rtems-default-tools.bset" $cfg/6/rtems-default.bset
  grep -v -F "%{with_rtems_gdb}" $cfg/tools/rtems-default-tools.bset; } > $cfg/od/rtems-aarch64.bset
jobs=$( (nproc 2>/dev/null || sysctl -n hw.ncpu) )
(cd rtems-source-builder-$VER/rtems &&
 ../source-builder/sb-set-builder --prefix="$PREFIX" --jobs="$jobs" od/rtems-aarch64)

# The kernel and BSP.
cd rtems-$VER
cat > config.ini <<INI
[aarch64/zynqmp_qemu]
BSP_XILINX_ZYNQMP_RAM_LENGTH = 0x80000000
RTEMS_POSIX_API = True
BUILD_TESTS = False
INI
PATH=$PREFIX/bin:$PATH ./waf configure --prefix="$PREFIX"
PATH=$PREFIX/bin:$PATH ./waf
PATH=$PREFIX/bin:$PATH ./waf install
echo "RTEMS $VER tools and the zynqmp_qemu BSP are in $PREFIX"
