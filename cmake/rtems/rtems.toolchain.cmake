# RTEMS 6: the headless server, linked with the operating system into one
# image. See OD_RTEMS in CMakeLists.txt and docs/rtems.md.
#
#   cmake -B build-rtems -DCMAKE_TOOLCHAIN_FILE=cmake/rtems/rtems.toolchain.cmake
#
# OD_RTEMS_PREFIX is where the RTEMS Source Builder put the tools and where
# the BSP was installed (tools/rtems/build_toolchain.sh does both);
# OD_RTEMS_BSP is the board: zynqmp_qemu by default, the Xilinx ZynqMP's four
# Cortex-A53s as QEMU's xlnx-zcu102 machine emulates them, which is what CI
# boots. Not a53_lp64_qemu (QEMU's "virt"), although it is the plainer
# board: it never turns the MMU on, so all of RAM is Device memory, where a
# 16-byte store that is not 16-byte aligned faults -- and compiled C++ makes
# them constantly. RTEMS's own heap faulted on one before the first thread.
set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR aarch64)
set(OD_RTEMS_TARGET TRUE)

if(NOT OD_RTEMS_PREFIX)
    if(DEFINED ENV{OD_RTEMS_PREFIX})
        set(OD_RTEMS_PREFIX "$ENV{OD_RTEMS_PREFIX}")
    else()
        set(OD_RTEMS_PREFIX "$ENV{HOME}/opt/od-rtems")
    endif()
endif()
set(OD_RTEMS_PREFIX "${OD_RTEMS_PREFIX}" CACHE PATH "RTEMS tools and BSP prefix")
set(OD_RTEMS_BSP "zynqmp_qemu" CACHE STRING "RTEMS BSP (aarch64)")
set(CMAKE_TRY_COMPILE_PLATFORM_VARIABLES OD_RTEMS_PREFIX OD_RTEMS_BSP)

set(_t "${OD_RTEMS_PREFIX}/bin/aarch64-rtems6-")
set(CMAKE_C_COMPILER   "${_t}gcc")
set(CMAKE_CXX_COMPILER "${_t}g++")
set(CMAKE_ASM_COMPILER "${_t}gcc")
set(CMAKE_AR     "${_t}ar" CACHE FILEPATH "")
set(CMAKE_RANLIB "${_t}ranlib" CACHE FILEPATH "")
set(CMAKE_OBJCOPY "${_t}objcopy" CACHE FILEPATH "")

# What RTEMS's own lib/pkgconfig/aarch64-rtems6-<bsp>.pc says: the CPU and
# its two errata workarounds, and -qrtems with the BSP's library directory,
# which is where the linker script and start file are found.
set(_bsp "${OD_RTEMS_PREFIX}/aarch64-rtems6/${OD_RTEMS_BSP}")
set(_abi "-mno-outline-atomics -mcpu=cortex-a53 -mfix-cortex-a53-835769 -mfix-cortex-a53-843419")
set(_flags "${_abi} -isystem ${_bsp}/lib/include -B${_bsp}/lib -qrtems -ffunction-sections -fdata-sections")
set(CMAKE_C_FLAGS_INIT   "${_flags}")
set(CMAKE_CXX_FLAGS_INIT "${_flags}")
set(CMAKE_ASM_FLAGS_INIT "${_flags}")
set(CMAKE_EXE_LINKER_FLAGS_INIT "-Wl,--gc-sections")
set(CMAKE_EXECUTABLE_SUFFIX ".exe")

set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
set(CMAKE_FIND_ROOT_PATH "${_bsp}" "${OD_RTEMS_PREFIX}/aarch64-rtems6")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
