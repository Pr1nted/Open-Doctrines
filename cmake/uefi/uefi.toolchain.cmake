# CMake toolchain file for the UEFI build: x86-64, no operating system.
#
#   tools/uefi/build_toolchain.sh ~/opt/od-uefi
#   cmake -S . -B build-uefi -G Ninja -DCMAKE_BUILD_TYPE=Release \
#         -DCMAKE_TOOLCHAIN_FILE=cmake/uefi/uefi.toolchain.cmake -DOD_UEFI_PREFIX=~/opt/od-uefi
#   cmake --build build-uefi --target OpenDoctrines     -> build-uefi/OpenDoctrines.efi
#
# The compiler is GCC for x86_64-elf over newlib (tools/uefi/build_toolchain.sh);
# the game is linked as one position-independent ELF image and converted to a
# PE32+ EFI application by tools/uefi/link_efi.sh, which stands in for the
# link step below.
set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
set(OD_UEFI_TARGET TRUE)

if(NOT OD_UEFI_PREFIX)
    if(DEFINED ENV{OD_UEFI_PREFIX})
        set(OD_UEFI_PREFIX "$ENV{OD_UEFI_PREFIX}")
    else()
        set(OD_UEFI_PREFIX "$ENV{HOME}/opt/od-uefi")
    endif()
endif()
set(OD_UEFI_PREFIX "${OD_UEFI_PREFIX}" CACHE PATH "Where tools/uefi/build_toolchain.sh installed the UEFI cross compiler")
set(_odu "${OD_UEFI_PREFIX}/bin/x86_64-elf")

set(CMAKE_C_COMPILER   "${_odu}-gcc")
set(CMAKE_CXX_COMPILER "${_odu}-g++")
set(CMAKE_ASM_COMPILER "${_odu}-gcc")
set(CMAKE_AR           "${_odu}-ar"      CACHE FILEPATH "")
set(CMAKE_RANLIB       "${_odu}-ranlib"  CACHE FILEPATH "")
set(CMAKE_STRIP        "${_odu}-strip"   CACHE FILEPATH "")
set(CMAKE_OBJCOPY      "${_odu}-objcopy" CACHE FILEPATH "")

# Position-independent, no red zone (firmware interrupts share the stack),
# baseline x86-64 (SSE2; the firmware enables no AVX state), and sections
# the linker can drop.
# _POSIX_TIMERS and _POSIX_MONOTONIC_CLOCK: newlib declares clock_gettime and
# CLOCK_MONOTONIC only for the systems it knows have them, and this one does
# (src/platform/uefi/syscalls.c, from the time-stamp counter).
set(_odu_flags "-fPIC -mno-red-zone -march=x86-64 -ffunction-sections -fdata-sections -D_POSIX_TIMERS=1 -D_POSIX_MONOTONIC_CLOCK=200112L")
set(CMAKE_C_FLAGS_INIT   "${_odu_flags}")
set(CMAKE_CXX_FLAGS_INIT "${_odu_flags}")
set(CMAKE_ASM_FLAGS_INIT "${_odu_flags}")

# Try-compiles link nothing: there is no executable format to link a test
# program into until the image is assembled.
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

set(CMAKE_EXECUTABLE_SUFFIX ".efi")
set(CMAKE_EXECUTABLE_SUFFIX_C ".efi")
set(CMAKE_EXECUTABLE_SUFFIX_CXX ".efi")
get_filename_component(_odu_root "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
set(CMAKE_CXX_LINK_EXECUTABLE
    "sh ${_odu_root}/tools/uefi/link_efi.sh ${OD_UEFI_PREFIX} <TARGET> <OBJECTS> <LINK_LIBRARIES>")
set(CMAKE_C_LINK_EXECUTABLE "${CMAKE_CXX_LINK_EXECUTABLE}")

set(CMAKE_FIND_ROOT_PATH "${OD_UEFI_PREFIX}/x86_64-elf")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
