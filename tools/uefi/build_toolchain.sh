#!/bin/sh
# Build the cross toolchain the UEFI port compiles with: binutils, GCC (C and
# C++) and newlib for x86_64-elf, with the target libraries built the way a
# UEFI application has to be:
#
#   -fPIC          the image is linked as one position-independent ELF object
#                  and relocates itself at entry (src/platform/uefi/crt0.S);
#                  firmware loads it wherever it likes
#   -mno-red-zone  firmware timer interrupts run on the application's stack,
#                  and would overwrite the 128 bytes below %rsp that the SysV
#                  ABI otherwise lets a leaf function use without asking
#
# newlib is built WITHOUT its own system calls (--disable-newlib-supplied-
# syscalls): src/platform/uefi/syscalls.c answers _read, _write, _open, _sbrk
# and the rest from UEFI boot services.
#
# libstdc++ is hosted (strings, containers, iostreams, std::filesystem), with no
# threads. Its <filesystem> needs <dirent.h>, which newlib's generic target
# does not have, so the port's own header is copied into the sysroot before
# libstdc++ is configured; opendir() and friends are in the port, over UEFI's
# file protocol.
#
#   tools/uefi/build_toolchain.sh <prefix>        (default ~/opt/od-uefi)
#
# macOS (Homebrew gmp, mpfr, libmpc, isl) and Linux (libgmp-dev libmpfr-dev
# libmpc-dev) both work. About 20 minutes on 10 cores.
set -eu

PREFIX="${1:-$HOME/opt/od-uefi}"
TARGET=x86_64-elf
BINUTILS=binutils-2.43
GCC=gcc-14.2.0
NEWLIB=newlib-4.5.0.20241231
HERE=$(cd "$(dirname "$0")/../.." && pwd)
WORK="${OD_UEFI_TC_WORK:-$PREFIX.build}"
JOBS=$(getconf _NPROCESSORS_ONLN 2>/dev/null || sysctl -n hw.ncpu)

mkdir -p "$WORK" "$PREFIX"
cd "$WORK"

fetch() {  # url
  f=$(basename "$1")
  [ -f "$f" ] || curl -fL --retry 3 -o "$f.part" "$1" && { [ -f "$f" ] || mv "$f.part" "$f"; }
  d=${f%.tar.*}
  [ -d "$d" ] || tar xf "$f"
}
fetch https://ftp.gnu.org/gnu/binutils/$BINUTILS.tar.xz
fetch https://ftp.gnu.org/gnu/gcc/$GCC/$GCC.tar.xz
fetch https://sourceware.org/pub/newlib/$NEWLIB.tar.gz

GMPOPTS=""
if command -v brew >/dev/null 2>&1; then
  GMPOPTS="--with-gmp=$(brew --prefix gmp) --with-mpfr=$(brew --prefix mpfr) \
           --with-mpc=$(brew --prefix libmpc) --with-isl=$(brew --prefix isl)"
fi
# GCC 14's bundled zlib does not compile against a current macOS SDK (its
# fdopen macro meets the SDK's declaration); every Mac has a zlib of its own.
[ "$(uname -s)" = Darwin ] && GMPOPTS="$GMPOPTS --with-system-zlib"

TFLAGS="-O2 -g -fPIC -mno-red-zone -ffunction-sections -fdata-sections"
export PATH="$PREFIX/bin:$PATH"
SYSROOT="$PREFIX/$TARGET"

ZLIBOPT=""
[ "$(uname -s)" = Darwin ] && ZLIBOPT="--with-system-zlib"

# MAKEINFO=true: no texinfo needed, the manuals are not built.
if [ ! -x "$PREFIX/bin/$TARGET-ld" ]; then
  rm -rf b-binutils && mkdir b-binutils && cd b-binutils
  ../$BINUTILS/configure --target=$TARGET --prefix="$PREFIX" $ZLIBOPT \
    --enable-targets=x86_64-elf,x86_64-pep --disable-nls --disable-werror \
    --disable-gdb --disable-gprofng --with-sysroot="$SYSROOT" MAKEINFO=true
  make -j"$JOBS" MAKEINFO=true && make install MAKEINFO=true
  cd ..
fi

GCCOPTS="--target=$TARGET --prefix=$PREFIX --with-sysroot=$SYSROOT \
  --with-native-system-header-dir=/include --with-newlib \
  --disable-nls --disable-shared --disable-threads --disable-multilib \
  --disable-libssp --disable-libquadmath --disable-libgomp --disable-libatomic \
  --disable-libvtv --disable-libsanitizer --disable-lto --disable-libstdcxx-pch \
  --enable-languages=c,c++ --enable-libstdcxx-filesystem-ts --enable-initfini-array --disable-tls $GMPOPTS"
# --disable-tls: thread_local through libgcc's emulation (__emutls_get_address)
# rather than %fs and a dynamic loader's __tls_get_addr, neither of which there
# is. The way DJGPP's GCC does it; with one thread, a lookup and a call.
# --enable-initfini-array: a bare-metal cross build cannot test for .init_array
# support, so without this GCC falls back to .ctors, which needs crti/crtn and
# an _init the port does not have. Constructors never ran, and nor did the
# frame registration exceptions depend on.

# Stage 1: the compiler and libgcc, enough to build newlib.
if [ ! -x "$PREFIX/bin/$TARGET-gcc" ]; then
  rm -rf b-gcc && mkdir b-gcc && cd b-gcc
  ../$GCC/configure $GCCOPTS MAKEINFO=true \
    CFLAGS_FOR_TARGET="$TFLAGS" CXXFLAGS_FOR_TARGET="$TFLAGS"
  make -j"$JOBS" all-gcc all-target-libgcc MAKEINFO=true
  make install-gcc install-target-libgcc MAKEINFO=true
  cd ..
fi

if [ ! -f "$SYSROOT/lib/libc.a" ]; then
  rm -rf b-newlib && mkdir b-newlib && cd b-newlib
  ../$NEWLIB/configure --target=$TARGET --prefix="$PREFIX" \
    --disable-newlib-supplied-syscalls --disable-newlib-multithread \
    --enable-newlib-io-long-long --enable-newlib-io-c99-formats \
    --enable-newlib-register-fini --disable-nls MAKEINFO=true \
    CFLAGS_FOR_TARGET="$TFLAGS"
  make -j"$JOBS" MAKEINFO=true && make install MAKEINFO=true
  cd ..
fi

# The headers newlib's generic target leaves out and libstdc++ wants.
cp -R "$HERE/src/platform/uefi/sysroot-include/." "$SYSROOT/include/"

# Stage 2: libstdc++, now that there is a libc to configure it against.
if [ ! -f "$SYSROOT/lib/libstdc++.a" ]; then
  cd b-gcc
  make -j"$JOBS" all-target-libstdc++-v3 MAKEINFO=true
  make install-target-libstdc++-v3 MAKEINFO=true
  cd ..
fi

echo "toolchain: $PREFIX/bin/$TARGET-g++"
"$PREFIX/bin/$TARGET-g++" --version | head -1
