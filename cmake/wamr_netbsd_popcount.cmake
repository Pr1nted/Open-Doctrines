# Rename WAMR's popcount helpers so they do not collide with NetBSD's libc.
#
#   cmake -DWAMR_SRC=<wamr source dir> -P cmake/wamr_netbsd_popcount.cmake
#
# WHAT IS BROKEN UPSTREAM (WAMR 2.4.5)
#
# Both interpreters define
#
#     static inline uint32 popcount32(uint32 u)
#     static inline uint32 popcount64(uint64 u)
#
# and NetBSD's <strings.h> already declares popcount32() and popcount64() as
# ordinary libc functions, visible by default (_NETBSD_SOURCE). GCC refuses:
#
#     error: static declaration of 'popcount32' follows non-static declaration
#
# A -D rename cannot fix it: the macro renames NetBSD's declaration too, and the
# clash moves with it. So the source is edited: every popcount32/popcount64 in
# the two interpreter files becomes wamr_popcount32/wamr_popcount64. They are
# file-local statics, so nothing outside the file names them. Applied on every
# platform, like the other WAMR patches: a source tree that differs per host is
# one nobody can reproduce.

if(NOT DEFINED WAMR_SRC)
    message(FATAL_ERROR "wamr_netbsd_popcount.cmake: pass -DWAMR_SRC=<dir>")
endif()

foreach(_name wasm_interp_fast.c wasm_interp_classic.c)
    set(_f "${WAMR_SRC}/core/iwasm/interpreter/${_name}")
    if(NOT EXISTS "${_f}")
        message(FATAL_ERROR "wamr_netbsd_popcount.cmake: no such file: ${_f}")
    endif()
    file(READ "${_f}" _src)
    string(FIND "${_src}" "wamr_popcount32" _done)
    if(NOT _done EQUAL -1)
        # The patch step re-runs whenever the tree is re-populated.
        continue()
    endif()
    string(FIND "${_src}" "static inline uint32\npopcount32(uint32 u)" _at)
    if(_at EQUAL -1)
        message(FATAL_ERROR "wamr_netbsd_popcount.cmake: ${_name} changed; popcount32 is not where it was")
    endif()
    string(REPLACE "popcount32" "wamr_popcount32" _src "${_src}")
    string(REPLACE "popcount64" "wamr_popcount64" _src "${_src}")
    file(WRITE "${_f}" "${_src}")
endforeach()
message(STATUS "WAMR: popcount helpers renamed (NetBSD libc declares the same names)")
