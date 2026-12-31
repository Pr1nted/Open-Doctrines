# Open Doctrines in Scratch: the headless server for the machine "Linux on
# Scratch" emulates -- cnlohr's mini-rv32ima, RV32IMA with no MMU, 64 MiB,
# plus the F and D that tools/scratch/odnet.js adds -- built with the
# Buildroot toolchain tools/scratch/build_toolchain.sh makes. Programs there
# are bFLT; the toolchain's gcc writes one when it links with -Wl,-elf2flt
# (elf2flt converts the ELF it would have produced).
#
#   cmake -S . -B build-rv32 -G Ninja -DCMAKE_BUILD_TYPE=MinSizeRel \
#         -DCMAKE_TOOLCHAIN_FILE=cmake/scratch/rv32.toolchain.cmake \
#         -DOD_RV32_HOST=/work/buildroot/output/host
#   cmake --build build-rv32 --target OpenDoctrinesServer
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR riscv32)
set(OD_SCRATCH_TARGET TRUE)

if(NOT OD_RV32_HOST)
    if(DEFINED ENV{OD_RV32_HOST})
        set(OD_RV32_HOST "$ENV{OD_RV32_HOST}")
    else()
        set(OD_RV32_HOST "/work/buildroot/output/host")
    endif()
endif()
set(OD_RV32_HOST "${OD_RV32_HOST}" CACHE PATH "Buildroot's output/host for mini-rv32ima")
set(CMAKE_TRY_COMPILE_PLATFORM_VARIABLES OD_RV32_HOST)

set(_t "${OD_RV32_HOST}/bin/riscv32-buildroot-linux-uclibc-")
set(CMAKE_C_COMPILER   "${_t}gcc")
set(CMAKE_CXX_COMPILER "${_t}g++")
set(CMAKE_AR     "${_t}ar" CACHE FILEPATH "")
set(CMAKE_RANLIB "${_t}ranlib" CACHE FILEPATH "")
set(CMAKE_STRIP  "${_t}strip" CACHE FILEPATH "")

# No MMU means no demand paging: the whole program is in RAM while it runs, so
# size is memory. Sections let the linker drop what nothing reaches.
# No small-data sections either: elf2flt's linker script has no place for
# RISC-V's .srodata.*, so the linker put them after .data and elf2flt refused
# the result ("text overlaps data").
# -fPIC as Buildroot's own packages are built for bFLT (package/Makefile.in):
# the loader moves a program by rewriting its GOT and data words and cannot
# patch the absolute addresses medlow code builds with lui.
# Linker relaxation stays on, as for every Buildroot package: it is the pass
# that turns uClibc start-up's PC-relative reference to the weak, undefined
# _init into a literal 0. Without it the reference is "the start of the
# program" once loaded, and start-up calls it.
# No fused multiply-adds: the Scratch FPU (tools/scratch/odnet.js) has to do
# them in JavaScript, which has no fma, and rounds twice. Unfused, every FP
# instruction the game uses is exact there.
set(_flags "-fPIC -ffunction-sections -fdata-sections -msmall-data-limit=0 -ffp-contract=off")
set(CMAKE_C_FLAGS_INIT   "${_flags}")
set(CMAKE_CXX_FLAGS_INIT "${_flags}")
# A bFLT stack is fixed when the file is written (elf2flt -s); the default 4 KB
# would not survive the first JSON parse. 1 MiB, like the RTEMS port's task.
# -r loads code and data together into RAM. Without it the kernel maps the
# code from the file and puts the data elsewhere, but the code finds its GOT
# by a PC-relative offset from itself, so it reads the unrelocated copy that
# follows the code in the file (the first store, in uClibc's start-up, faults).
# -z compresses it (gzip; the kernel's CONFIG_BINFMT_ZFLAT): on this machine
# the file itself sits in RAM, 9.4 MB as it is and about 3 MB compressed.
set(CMAKE_EXE_LINKER_FLAGS_INIT "-Wl,--gc-sections -Wl,-elf2flt=-s1048576 -Wl,-elf2flt=-r -Wl,-elf2flt=-z")
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

set(CMAKE_SYSROOT "${OD_RV32_HOST}/riscv32-buildroot-linux-uclibc/sysroot")
set(CMAKE_FIND_ROOT_PATH "${CMAKE_SYSROOT}")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
