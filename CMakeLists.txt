cmake_minimum_required(VERSION 3.20)

# Set BEFORE project(), which is the only place it takes effect.
#
# Without this the binary's minimum OS is whatever SDK the build machine
# happens to have, and nothing warns you. A build here produced a binary
# stamped `minos 26.0` while Info.plist advertised LSMinimumSystemVersion 11.0
# -- so the app store page said Big Sur and the executable refused to launch on
# anything below macOS 26. CI would have shipped a different (equally wrong)
# floor again, set by the runner image rather than by any decision.
#
# 11.0 because that is what Info.plist has always claimed, and because it is
# the first release on Apple Silicon: below it there is no arm64 build to want.
# Raising it is a deliberate choice to drop machines, so it belongs here in one
# place next to the version, not in whatever Xcode a contributor installed.
if(APPLE)
    set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "Minimum macOS version")
endif()

# String tests without regex. Each sets <out> to TRUE or FALSE.
#   od_contains_any(<out> <string> <needle>...)     any needle anywhere in it
#   od_starts_with_any(<out> <string> <prefix>...)  it begins with any prefix
function(od_contains_any out str)
    foreach(needle IN LISTS ARGN)
        string(FIND "${str}" "${needle}" at)
        if(NOT at EQUAL -1)
            set(${out} TRUE PARENT_SCOPE)
            return()
        endif()
    endforeach()
    set(${out} FALSE PARENT_SCOPE)
endfunction()
function(od_starts_with_any out str)
    foreach(prefix IN LISTS ARGN)
        string(FIND "${str}" "${prefix}" at)
        if(at EQUAL 0)
            set(${out} TRUE PARENT_SCOPE)
            return()
        endif()
    endforeach()
    set(${out} FALSE PARENT_SCOPE)
endfunction()
# MAJOR.MINOR.PATCH from the front of a version string ("1.3.4b" -> "1.3.4"):
# three runs of digits joined by dots, anything after the third run ignored.
# <out> is "" when the string does not start that way.
function(od_version_numeric str out)
    set(digits 0 1 2 3 4 5 6 7 8 9)
    set(parts "")
    string(LENGTH "${str}" n)
    set(i 0)
    foreach(part RANGE 1 3)
        set(num "")
        while(i LESS n)
            string(SUBSTRING "${str}" ${i} 1 c)
            if(NOT c IN_LIST digits)
                break()
            endif()
            string(APPEND num "${c}")
            math(EXPR i "${i} + 1")
        endwhile()
        if(num STREQUAL "")
            set(${out} "" PARENT_SCOPE)
            return()
        endif()
        list(APPEND parts "${num}")
        if(part LESS 3)
            set(c "")
            if(i LESS n)
                string(SUBSTRING "${str}" ${i} 1 c)
            endif()
            if(NOT c STREQUAL ".")
                set(${out} "" PARENT_SCOPE)
                return()
            endif()
            math(EXPR i "${i} + 1")
        endif()
    endforeach()
    list(JOIN parts "." joined)
    set(${out} "${joined}" PARENT_SCOPE)
endfunction()

# The version lives in one file, ./VERSION, in the form MAJOR.MINOR.PATCH plus a
# state letter (a alpha, b beta, r release, s snapshot, optionally followed by a
# snapshot counter). tools/release.py is the only thing that edits it.
#
# CMake's project() takes only the numeric part; the full string, letter and all,
# is what the game displays and stamps into saves. Deriving both from one file is
# what stops the packaged version and the displayed version disagreeing, which is
# exactly what happened while CMakeLists said 1.0.2 and Game.cpp said 1.0.2a.
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" OD_VERSION_RAW)
string(STRIP "${OD_VERSION_RAW}" OD_VERSION_FULL)
# Editing VERSION must RE-CONFIGURE, not just rebuild.
#
# Both places the version lands -- the OD_VERSION_STRING compile definition and
# the macOS Info.plist -- are written at configure time, and a plain
# `cmake --build` does not re-run configure. Without this line CMake has no
# reason to think anything changed, so an existing build tree keeps stamping
# whatever version it was first configured with: bumping VERSION to 1.0.6a left
# the app reporting 1.0.5a in its About box, in its bundle, and in every save
# it wrote, with a correct VERSION file sitting in the tree the whole time.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
             "${CMAKE_CURRENT_SOURCE_DIR}/VERSION")
od_version_numeric("${OD_VERSION_FULL}" OD_VERSION_NUMERIC)
if(OD_VERSION_NUMERIC STREQUAL "")
    message(FATAL_ERROR "VERSION file is malformed: '${OD_VERSION_FULL}'")
endif()

# Platform files for systems CMake does not know (cmake/platform/Platform/).
# Read by project(), so set before it.
list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake/platform")
project(OpenDoctrines VERSION ${OD_VERSION_NUMERIC})

# GCC 8's std::filesystem lives in a library of its own, libstdc++fs, which
# GCC 9 folded into libstdc++. DragonFly's system compiler is GCC 8.3, where
# every filesystem call was an undefined reference at link.
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 9)
    link_libraries(stdc++fs)
endif()

# Haiku keeps the BSD socket API in libnetwork, not libc, and every target
# here that touches the network -- the game, the server and a good share of
# the tests -- would otherwise fail to link one undefined socket() at a time.
if(HAIKU)
    link_libraries(network)
endif()

# ILLUMOS: the whole POSIX and extension API, for every target and every
# dependency fetched below. Code that asks for a narrow standard -- GLFW's
# posix_time.c sets _POSIX_C_SOURCE 199309L itself -- otherwise loses
# declarations illumos keeps behind __EXTENSIONS__ (clock_gettime there), and
# C treats the call as implicit, which raylib builds as an error. The usual
# illumos answer; pkgsrc and OmniOS build ports the same way.
#
# And the BSD socket calls live in libsocket and libnsl there, not libc:
# every target links them (the game, the server, the tests). Unifico's
# OpenIndiana build failed to link its tests without them.
if(CMAKE_SYSTEM_NAME STREQUAL "SunOS")
    add_compile_definitions(__EXTENSIONS__)
    link_libraries(socket nsl)
    # GCC on illumos predefines `sun` as 1 (and `unix`), the way it did on
    # every Sun before C was standardised; GlobeView's `sun()` became `1()`.
    add_compile_options(-Usun)
endif()
add_compile_definitions(OD_VERSION_STRING="${OD_VERSION_FULL}")
message(STATUS "OpenDoctrines version ${OD_VERSION_FULL}")

# ── The Windows root certificate store ──
#
# Windows does not keep its trusted roots in a PEM file. They live in the
# Schannel store, reachable only through CryptoAPI, so src/net/TlsSocket.cpp
# reads them with CertOpenSystemStoreW -- which lives in crypt32.
#
# Reported symptom before this: signing in to the account service worked on
# macOS and on the web and failed on Windows. macOS finds /etc/ssl/cert.pem;
# the web build never runs TlsSocket because the browser does its own TLS; and
# on Windows every path in the bundle list missed, so the connection was
# refused with "no system certificate store was found". Refusing was correct.
# Having no way to succeed was the bug.
#
# GLOBAL, not per target, deliberately. TEN targets compile TlsSocket.cpp and
# each would fail to link on Windows alone -- a break nobody here can see,
# because there is no Windows machine on this project (it is found in CI, one
# platform late). crypt32 is a system import library and costs a build that
# does not call it nothing, so the version that cannot be forgotten is the
# right one. See put-the-guard-where-forgetting-is-impossible.
if(WIN32)
    link_libraries(crypt32)
endif()

# Link the MSVC runtime STATICALLY, so a Windows build needs nothing installed
# before it will start.
#
# The default is /MD, which leaves VCRUNTIME140.dll, VCRUNTIME140_1.dll and
# MSVCP140.dll as external dependencies. Those are not part of Windows -- they
# arrive with the Visual C++ Redistributable -- and the packages ship no DLLs at
# all. On a machine without the redistributable a GUI-subsystem executable dies
# before main(), with no window and frequently no message: the player
# double-clicks the game and nothing whatsoever happens. v1.0.3a shipped that
# way and did not start.
#
# Static rather than copying the three DLLs beside the exe, because the zip is a
# real distribution channel and so is itch: the itch app unpacks a zip and runs
# what is inside, with no installer anywhere in the path to deliver a
# redistributable first. One setting fixes every channel at once; app-local DLLs
# would have to be got right in the zip, the NSIS installer and the itch upload
# separately, and the failure when one is missed is this same silent one.
#
# It must be set before any target is created, and it needs policy CMP0091,
# which the cmake_minimum_required(3.20) at the top of this file already selects.
# MSVC is only defined once project() has run, hence the position here.
if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

    # ── THE SOURCES ARE UTF-8, AND MSVC HAS TO BE TOLD ──
    #
    # Without this MSVC reads them in the machine's ANSI codepage, so every
    # non-ASCII literal is silently mangled -- and the game has them: the
    # dialogue markup uses "§" to toggle the accent colour, written straight
    # into src/dialog/DialogScript.cpp. The Windows build parsed it as two
    # bytes of something else and the accent never applied, which the dialogue
    # tests caught the first time a Windows runner got far enough to run them
    # (it had been timing out before). gcc and clang already assume UTF-8.
    add_compile_options(/utf-8)

    # Compile a project's source files in parallel.
    #
    # Without this a Windows build is effectively SERIAL, and not because the
    # machine is slow. `cmake --build -j4` means four parallel compiles under
    # make and Ninja, but under the Visual Studio generator it becomes MSBuild
    # /m:4 -- four parallel *projects*. Every build here names one target, so
    # there is one project, and cl.exe walks its fifty translation units one at
    # a time while three cores sit idle.
    #
    # Measured on the same CI runners, all with -j4: the qualify build took
    # 24 minutes on Windows against 10 on Linux and 12 on macOS, and Windows
    # was cancelled at the job's 30 minute cap before its tests could finish.
    # Same core count, same work, one platform doing it one file at a time.
    #
    # CI has since moved to Ninja, which parallelises at the file and makes
    # this a no-op there -- cl.exe gets one source at a time either way. It
    # stays for everyone building with the Visual Studio generator, which is
    # what CMake still picks by default on Windows and what Visual Studio and
    # CLion use: the slow build is the default one, and a flag in the build
    # file reaches them where a line in a workflow does not.
    #
    # /MP with no number uses the effective processor count. It is safe with
    # precompiled headers and applies to the fetched dependencies too, which
    # are several of the heaviest translation units in the build.
    #
    # C and C++ only. WAMR assembles invokeNative with ml64, and an assembler
    # handed a compiler switch it has never heard of stops rather than ignores
    # it -- so an unguarded add_compile_options would trade a slow Windows
    # build for one that does not link.
    add_compile_options($<$<COMPILE_LANGUAGE:C,CXX>:/MP>)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# --- 32-bit and non-x86 targets ---
#
# Set here, ahead of every FetchContent dependency, so the game and everything
# it links are compiled the same way.
#
# 32-BIT WINDOWS GETS ITS WHOLE ADDRESS SPACE. A 32-bit process is capped at
# 2 GB unless it says it can use addresses above that; with the flag, 64-bit
# Windows gives it 4 GB. Measured on the 32-bit build: loading the full modern
# map (1,642 provinces) peaks at 278 MB of address space, 97 MB resident -- so
# this is headroom for the renderer's textures and a long session, not a fix
# for a known shortfall. Safe because nothing in the source does signed
# arithmetic on pointers (audited for this port).
if(MSVC AND CMAKE_SIZEOF_VOID_P EQUAL 4)
    add_link_options(/LARGEADDRESSAWARE)

    # SAFESEH OFF, ON 32-BIT WINDOWS ONLY, BECAUSE WAMR HAS HAND-WRITTEN ASM.
    #
    # Safe SEH is a 32-bit-only mitigation: the linker collects every exception
    # handler into a table the loader validates against, and refuses any object
    # that does not declare one. WAMR's invokeNative_ia32.asm is hand-written
    # and declares nothing, so the link ends at
    #
    #   iwasm.lib(invokeNative_ia32.obj) : error LNK2026: module unsafe for
    #       SAFESEH image
    #   OpenDoctrines.exe : fatal error LNK1281: Unable to generate SAFESEH image
    #
    # This is why no release has ever carried a windows-x86 build: 1.2.2a
    # shipped win64 and nothing else, and the platform added in #12 was stopped
    # at configure by a missing odseal prebuilt until that was fixed, so the
    # link was never reached to fail.
    #
    # WHAT IT COSTS, honestly: 32-bit x86 loses the SEH-handler check. Nothing
    # else does -- x64 and Arm64 use table-driven SEH, where the data is in the
    # binary's own unwind tables and there is no flag to turn off. The
    # alternative was building 32-bit Windows without mods at all, which trades
    # a mitigation nobody else has for a feature everybody else has.
    add_link_options(/SAFESEH:NO)
endif()

# 32-BIT LINUX GETS 64-BIT FILE OFFSETS, the standard flag every 32-bit build
# carries, so a save, model or archive past 2 GB is a size and not an error.
# NOT _TIME_BITS=64: that changes time_t's ABI against the system libraries,
# and Ubuntu's 32-bit Arm and x86 releases disagree on it. The one place a
# 32-bit time_t mattered (announcement dates after 2038) is handled in code.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT ANDROID AND CMAKE_SIZEOF_VOID_P EQUAL 4)
    add_compile_definitions(_FILE_OFFSET_BITS=64)
endif()

# 32-BIT x86 DOES ITS FLOATING POINT IN SSE2, LIKE EVERY OTHER BUILD. GCC's
# default for i686 is the x87 FPU, which keeps intermediates at 80 bits: a value
# held in a register and the same value stored to a float differ in the last
# bits, so the same calculation can give two answers depending on where the
# compiler spilled it. Measured, not theorised: NationalisationTest's
# `outputMul(5.0f) == outputMul(1.0f)` -- two calls to one clamped function --
# failed on the i686 build and nowhere else. It also means a 32-bit x86 Linux
# copy would compute the simulation slightly differently from x64. SSE2 makes
# float and double round exactly as on x64; MSVC's 32-bit default has been SSE2
# since 2012, so only GCC and Clang need telling. Every x86 CPU since 2003 has it.
#
# NOT EMSCRIPTEN: wasm32 also has 4-byte pointers, and Emscripten's toolchain
# reports CMAKE_SYSTEM_PROCESSOR as "x86" for historical reasons -- so without
# this the web build was handed -msse2, which em++ refuses without -msimd128.
#
# NOT DJGPP: DOS promises a Pentium (packaging/dos/DOS.TXT), which has no SSE
# at all; the first DOSBox-X run died on a movss in a static initialiser. The
# DOS build is offline and single-player -- it never runs a simulation in step
# with another machine -- so x87's last-bit differences cost it nothing.
set(_od_x86_names i386 i486 i586 i686 x86 x86_64 amd64 AMD64)
if(NOT MSVC AND NOT EMSCRIPTEN AND NOT DJGPP AND CMAKE_SIZEOF_VOID_P EQUAL 4 AND
   CMAKE_SYSTEM_PROCESSOR IN_LIST _od_x86_names)
    add_compile_options($<$<COMPILE_LANGUAGE:C,CXX>:-msse2> $<$<COMPILE_LANGUAGE:C,CXX>:-mfpmath=sse>)
endif()

# NO EXECUTABLE STACK FROM HAND-WRITTEN ASSEMBLY. GNU ld marks the whole
# program's stack executable if any object lacks a .note.GNU-stack section, and
# WAMR's invokeNative_ia32.s (and the Arm and RISC-V ones) carry none -- the
# 32-bit build linked with "missing .note.GNU-stack section implies executable
# stack". An executable stack is a hardening loss, and SELinux or a hardened
# kernel can refuse to start such a binary at all. The assembler flag adds the
# note to every .s it builds. Apple's assembler has no such flag and no such
# problem; MSVC does not use GNU sections.
od_contains_any(_od_sys_gnu_ld "${CMAKE_SYSTEM_NAME}" Linux BSD DragonFly)
if(_od_sys_gnu_ld AND NOT EMSCRIPTEN)
    add_compile_options($<$<COMPILE_LANGUAGE:ASM>:-Wa,--noexecstack>)
endif()

# STACK CANARIES ON EVERY FRAME THAT COULD OVERFLOW, AND FORTIFIED LIBC.
#
# `ha` (the binary verifier) reported ~22k functions with a large stack frame
# and no canary. The toolchain default is plain -fstack-protector, which guards
# only a function holding a char array larger than eight bytes -- so almost
# nothing here was covered. -strong guards any function with a local array of
# any size or a local whose address is taken, which is the shape a stack
# overflow actually reaches, for a few instructions per guarded call that a
# turn-based game never feels. Set before FetchContent so the vendored code
# linked into the same binary is covered too, not just our own translation
# units.
#
# _FORTIFY_SOURCE swaps memcpy/strcpy/sprintf and the rest for variants that
# know the destination size and trap an overflow -- but it needs the optimiser
# to see those sizes, so at -O0 it is a no-op that only warns. Scoped to
# non-Debug for that reason; -U first so an SDK that already defines it does not
# warn about the redefinition.
#
# Not MSVC: /GS is its own stack cookie and is on by default. Not Emscripten:
# wasm bounds every access inside its linear memory already, so a canary buys
# nothing there and costs code size and speed the web build is tight on.
# Not on DJGPP: its libc has no stack-protector runtime (__stack_chk_fail,
# __stack_chk_guard), so every object compiles and the final link fails.
# Nor on RISC OS: UnixLib has no runtime for it either (the first GCCSDK link
# failed on the same two symbols).
od_contains_any(_od_cc_riscos "${CMAKE_C_COMPILER}" riscos)
# Nor on RTEMS, whose GCC ships no ssp.h for _FORTIFY_SOURCE to include,
# or UEFI, whose newlib is built without libssp (tools/uefi/build_toolchain.sh),
# or Linux on Scratch, whose uClibc is built without SSP (tools/scratch).
if(NOT MSVC AND NOT EMSCRIPTEN AND NOT DJGPP AND NOT OD_RTEMS_TARGET AND NOT OD_UEFI_TARGET AND
   NOT OD_SCRATCH_TARGET AND NOT (CMAKE_SYSTEM_NAME STREQUAL "RISCOS" OR _od_cc_riscos))
    add_compile_options($<$<COMPILE_LANGUAGE:C,CXX>:-fstack-protector-strong>)
    add_compile_options($<$<AND:$<COMPILE_LANGUAGE:C,CXX>,$<NOT:$<CONFIG:Debug>>>:-U_FORTIFY_SOURCE>)
    add_compile_options($<$<AND:$<COMPILE_LANGUAGE:C,CXX>,$<NOT:$<CONFIG:Debug>>>:-D_FORTIFY_SOURCE=2>)
endif()

# SOME TARGETS NEED libatomic FOR std::atomic. x86 and AArch64 do every size
# inline; riscv64 with GCC 12 or older does not for 1- and 2-byte operations
# (std::atomic<bool>), and the link fails with undefined __atomic_* symbols
# that do not mention atomics. Probe instead of guessing by architecture.
#
# Not on devkitPro's consoles (Wii, 3DS): a probe program cannot link there
# without libogc/libctru's system libraries, which the toolchain files add only
# to real targets, so the probe fails whatever the atomics do. The game itself
# links against them, and is what would report a missing __atomic_* instead.
include(CheckCXXSourceCompiles)
set(od_atomic_probe "
#include <atomic>
#include <cstdint>
std::atomic<bool> b; std::atomic<std::uint8_t> c; std::atomic<std::int64_t> i;
int main() { b.exchange(true); c.fetch_add(1); return (int)i.fetch_add(1); }")
od_starts_with_any(_od_sys_nintendo "${CMAKE_SYSTEM_NAME}" Nintendo)
if(_od_sys_nintendo)
    set(OD_ATOMIC_INLINE TRUE)
else()
    check_cxx_source_compiles("${od_atomic_probe}" OD_ATOMIC_INLINE)
endif()
if(NOT OD_ATOMIC_INLINE)
    set(CMAKE_REQUIRED_LIBRARIES atomic)
    check_cxx_source_compiles("${od_atomic_probe}" OD_ATOMIC_WITH_LIB)
    unset(CMAKE_REQUIRED_LIBRARIES)
    if(OD_ATOMIC_WITH_LIB)
        link_libraries(atomic)
        message(STATUS "std::atomic needs libatomic on this target -- linking it")
    else()
        message(FATAL_ERROR "std::atomic does not link on this target, with or "
                            "without libatomic. Install the toolchain's libatomic.")
    endif()
endif()

# --- Raylib: try system first, fall back to FetchContent ---
#
# ...except when cross-compiling, where a system copy is the wrong answer. A
# Homebrew raylib is built for the host architecture ONLY, so asking for
# -DCMAKE_OSX_ARCHITECTURES=x86_64 on Apple Silicon -- which is how the Intel
# build gets qualified on an M1 with Rosetta rather than on a second machine --
# linked an arm64 library into an x86_64 target. It failed with a page of
# undefined raylib symbols (_BeginDrawing, _AttachAudioStreamProcessor, ...) and
# the single word "x86_64" as the only hint that architecture had anything to do
# with it. mbedTLS and WAMR were fine, because those are always built from source.
#
# A universal build fails the same comparison and lands here too, which is also
# right: one single-architecture .dylib cannot serve one.
option(OD_HEADLESS_SDL "Build the game on raylib's SDL backend for headless offscreen GL (CI/porting; not the shipped desktop build)" OFF)

# ── THE SHIPPED LINUX AND WINDOWS BUILDS ARE ON SDL, FOR TOUCH ──
#
# raylib's default desktop backend is GLFW, and GLFW has no touch API at all:
# GetTouchPointCount() is 0 on every desktop build, so src/Touch.cpp -- the
# trackpad-style touch the Android build has -- never ran on a Steam Deck, an
# ROG Ally, a Legion Go or a touchscreen laptop. A finger arrived only as the
# OS's emulated mouse: a click where it landed, no long-press right-click, no
# pinch to zoom, and the hover-driven half of the interface unreachable.
#
# raylib's SDL backend reports real touch points (and drives controllers
# through SDL's gamepad database, which knows the Deck's and the Ally's
# built-in pads). So Linux and Windows build on it, on SDL3. SDL is built from
# source and linked statically -- one version everywhere, nothing new for a
# player to install, and it cross-compiles with the same toolchain files.
#
# macOS keeps GLFW (no Mac has a touchscreen, and the bundle is tuned to it),
# and so do the BSDs, whose builds were just brought up on GLFW. Android and
# the web have their own backends. -DOD_DESKTOP_SDL=OFF goes back to GLFW.
#
# HAIKU IS SDL OR NOTHING: GLFW has no Haiku backend, so there the option is
# not a choice. It links the system SDL3 rather than building one (below).
# SERENITYOS LIKEWISE, and on its own SDL2: SDL3 has no SerenityOS backend,
# and SerenityOS's ports tree carries SDL2 with one.
#
# THE PS VITA TOO (VITA, set by VitaSDK's toolchain file): SDL3 has a Vita
# backend -- the screen, the buttons and sticks as a gamepad, both touch
# panels -- and is built from source here as on Linux.
# ── THE PS VITA LINKS NO POSITION-INDEPENDENT CODE ──
#
# Its loader has no GOT, and vita-elf-create refuses the R_ARM_BASE_PREL and
# R_ARM_GOT_BREL a PIC object emits ("Invalid relocation type 25"). odseal and
# dragoman already keep it off for themselves; with the network module on, 965
# such relocations still reached the link from somewhere else. So it is forced
# off for everything, here, before any dependency is added: these directory
# options are inherited by every FetchContent project, and come after a
# target's own -fPIC on its command line, where the last one wins.
if(VITA)
    set(CMAKE_POSITION_INDEPENDENT_CODE OFF)
    add_compile_options($<$<COMPILE_LANGUAGE:C,CXX,ASM>:-fno-pic>)
endif()
if((WIN32 OR CMAKE_SYSTEM_NAME STREQUAL "Linux" OR HAIKU OR CMAKE_SYSTEM_NAME STREQUAL "SerenityOS" OR VITA)
   AND NOT ANDROID AND NOT EMSCRIPTEN)
    set(od_desktop_sdl_default ON)
else()
    set(od_desktop_sdl_default OFF)
endif()
# ── SOFTWARE RENDERING, FOR SYSTEMS WITH NO USABLE OPENGL ──
#
# raylib 6 carries rlsw, an OpenGL-1.1-style rasteriser in plain C that draws
# into memory and hands SDL a surface to show. With it the game needs no GL
# driver at all -- what SerenityOS needs, whose LibGL is fixed-function 1.5
# with an unimplemented GLSL compiler. rlsw has render textures but no
# shaders: the custom shaders fail to load and fall back to raylib's default,
# so the globe and the map's lighting lose their effects and stay readable.
# On by default on SerenityOS, the system it exists for, and on the PS Vita,
# whose GPU has no OpenGL of its own: vitaGL provides one, but compiles its
# shaders with a library every player would have to extract from their own
# console first. Software rendering needs nothing installed.
if(CMAKE_SYSTEM_NAME STREQUAL "SerenityOS" OR VITA)
    set(od_software_render_default ON)
else()
    set(od_software_render_default OFF)
endif()
option(OD_SOFTWARE_RENDER "Render in software (raylib rlsw), with no OpenGL driver; needs OD_DESKTOP_SDL" ${od_software_render_default})

# ── OPENGL ES, FOR GPUS THAT STOP SHORT OF GL 3.3 ──
#
# The desktop game asks for OpenGL 3.3 core. A Raspberry Pi 4 or 5 offers GL
# 3.1 and GLES 3.1 (Mesa v3d), so there the game came up only through the
# software-GL relaunch -- llvmpipe on the Pi's CPU. OD_GLES builds raylib for
# OpenGL ES 2.0 instead, and the game picks the GLSL ES shader variants it
# already ships for Android and the web. raylib keeps its own GRAPHICS_API_*
# define private, so the game target is given GRAPHICS_API_OPENGL_ES2 itself
# (see below): without it the game would hand GLSL 3.30 to an ES context.
option(OD_GLES "Build the desktop game for OpenGL ES 2.0 (Raspberry Pi and other GLES-only GPUs); needs OD_DESKTOP_SDL" OFF)
if(OD_GLES)
    set(OPENGL_VERSION "ES 2.0" CACHE STRING "raylib renderer: OpenGL ES 2.0" FORCE)
endif()

# ── DOS ──
#
# DJGPP, 32-bit protected mode under a DPMI host. No OS windowing, no GL, no
# threads, no network stack, no sound API: so raylib runs on rlsw (above) and
# on a platform layer of the game's own, src/platform/dos/rcore_dos.c -- a VESA
# linear framebuffer, the INT 33h mouse and an IRQ 1 keyboard handler. raylib
# has no DOS platform, so it is built as PLATFORM=Memory (rlsw into a buffer)
# and that file is copied over the memory platform's own (see FetchContent
# below). raylib's audio module is left out (miniaudio needs threads) and
# src/platform/dos/NoAudio.cpp answers its API.
#
# The game is single-threaded here as it is on the web (OD_NO_THREADS, see
# src/util/Async.h), offline (no multiplayer transport, no mods' WASM runtime),
# and without HarfBuzz.
#
# ON A NON-DOS HOST the same option builds the same code against a stand-in
# screen in memory, which is how CI runs the DOS build's frame path and its
# single-threaded game on Linux, where a DJGPP binary cannot run.
if(DJGPP)
    set(od_dos_default ON)
else()
    set(od_dos_default OFF)
endif()
option(OD_DOS "Build for DOS (DJGPP): VESA framebuffer, rlsw, single-threaded, offline; on another host, the same against a stand-in screen" ${od_dos_default})
if(OD_DOS)
    set(OD_SOFTWARE_RENDER ON CACHE BOOL "" FORCE)
    set(OD_DESKTOP_SDL OFF CACHE BOOL "" FORCE)
    set(OD_ENABLE_NET OFF CACHE BOOL "" FORCE)
    set(OD_ENABLE_MODS OFF CACHE BOOL "" FORCE)
    set(OD_ENABLE_SHAPING OFF CACHE BOOL "" FORCE)
    # Worlds at 1/2 (peaks near 230 MB, measured). The full world reached the
    # 8192x4096 province raster in DOSBox-X and CWSDPMI stopped with "No swap
    # space!": DOS machines with the ~700 MB a full world needs are rare.
    set(OD_MAP_DIVISOR 2 CACHE STRING "Load worlds at 1/N raster resolution: 1, 2, 4 or 8" FORCE)
    if(DJGPP)
        list(PREPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake/dos")
    endif()
    message(STATUS "OD_DOS: raylib on rlsw and the game's DOS platform layer; single-threaded, offline")
endif()

# ── UEFI, WITH NO OPERATING SYSTEM ──
#
# A UEFI application on x86-64, started from the firmware's boot menu or shell
# (cmake/uefi/uefi.toolchain.cmake, tools/uefi/). As DOS: raylib on rlsw with
# a platform layer of the game's own, src/platform/uefi/rcore_uefi.c -- the
# Graphics Output Protocol for the screen, the firmware's keyboard and pointer
# protocols for input -- and the game single-threaded and offline, without
# HarfBuzz or the mods' WASM runtime. Underneath, newlib's system calls are
# answered from boot services (src/platform/uefi/syscalls.c): files on the
# volume the .efi was started from, a heap from the memory map, a TSC clock.
#
# The full world loads: QEMU's default 2 GiB is enough, and any PC with UEFI
# has more.
if(OD_UEFI_TARGET)
    set(od_uefi_default ON)
else()
    set(od_uefi_default OFF)
endif()
option(OD_UEFI "Build for UEFI (x86-64, no OS): GOP framebuffer, rlsw, single-threaded, offline" ${od_uefi_default})
if(OD_UEFI)
    if(NOT OD_UEFI_TARGET)
        message(FATAL_ERROR "OD_UEFI needs the UEFI toolchain: -DCMAKE_TOOLCHAIN_FILE=cmake/uefi/uefi.toolchain.cmake")
    endif()
    enable_language(ASM)
    set(OD_SOFTWARE_RENDER ON CACHE BOOL "" FORCE)
    set(OD_DESKTOP_SDL OFF CACHE BOOL "" FORCE)
    set(OD_ENABLE_NET OFF CACHE BOOL "" FORCE)
    set(OD_ENABLE_MODS OFF CACHE BOOL "" FORCE)
    set(OD_ENABLE_SHAPING OFF CACHE BOOL "" FORCE)
    # No threads to find: the DOS build's stand-in FindThreads serves.
    list(PREPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake/dos")
    message(STATUS "OD_UEFI: raylib on rlsw and the game's UEFI platform layer; single-threaded, offline")
endif()

# ── RTEMS ──
#
# The headless server on RTEMS 6, the real-time OS that flies on spacecraft
# (cmake/rtems/rtems.toolchain.cmake, tools/rtems/). The server, not the game:
# an RTEMS board has a serial console and no screen. The application and the
# kernel link into one image; src/platform/rtems/init.c configures RTEMS,
# unpacks the game's data (linked in as a tar archive) into the in-memory file
# system and calls the server's main(). What it runs is OD_RTEMS_ARGS --
# by default the self-play smoke test.
#
# RTEMS has POSIX threads, so the AI's threads are real ones; it has no
# network stack without libbsd, so the build is offline.
if(OD_RTEMS_TARGET)
    set(od_rtems_default ON)
else()
    set(od_rtems_default OFF)
endif()
option(OD_RTEMS "Build the headless server for RTEMS 6 (one image with the OS, data in RAM, offline)" ${od_rtems_default})
set(OD_RTEMS_ARGS "--simulate data/STDmaps/1939.odmap 3 RtemsCheck" CACHE STRING
    "The server command line an RTEMS image runs at start")
if(OD_RTEMS)
    if(NOT OD_RTEMS_TARGET)
        message(FATAL_ERROR "OD_RTEMS needs the RTEMS toolchain: -DCMAKE_TOOLCHAIN_FILE=cmake/rtems/rtems.toolchain.cmake")
    endif()
    enable_language(ASM)
    set(OD_SOFTWARE_RENDER ON CACHE BOOL "" FORCE)
    set(OD_DESKTOP_SDL OFF CACHE BOOL "" FORCE)
    set(OD_ENABLE_NET OFF CACHE BOOL "" FORCE)
    set(OD_ENABLE_MODS OFF CACHE BOOL "" FORCE)
    set(OD_ENABLE_SHAPING OFF CACHE BOOL "" FORCE)
    message(STATUS "OD_RTEMS: the headless server only; build the OpenDoctrinesServer target")
endif()

# ── SCRATCH ──
#
# The headless server for the machine "Linux on Scratch" emulates in TurboWarp
# (cmake/scratch/rv32.toolchain.cmake, tools/scratch/): cnlohr's mini-rv32ima,
# RV32IMA with no MMU and no FPU, 64 MiB, Linux with uClibc-ng and bFLT
# programs. The server, because the machine's screen is a text terminal; worlds
# at 1/8 resolution, because the whole program and its heap share 64 MiB; one
# thread, because that uClibc is built without them; offline, because the
# emulated machine has no network card (the game reaches it through Scratch --
# tools/scratch/odnet.js).
if(OD_SCRATCH_TARGET)
    set(od_scratch_default ON)
else()
    set(od_scratch_default OFF)
endif()
option(OD_SCRATCH "Build the headless server for Linux on Scratch (RV32IMA, no MMU, 64 MiB)" ${od_scratch_default})
if(OD_SCRATCH)
    if(NOT OD_SCRATCH_TARGET)
        message(FATAL_ERROR "OD_SCRATCH needs the mini-rv32ima toolchain: -DCMAKE_TOOLCHAIN_FILE=cmake/scratch/rv32.toolchain.cmake")
    endif()
    set(OD_SOFTWARE_RENDER ON CACHE BOOL "" FORCE)
    set(OD_DESKTOP_SDL OFF CACHE BOOL "" FORCE)
    set(OD_ENABLE_NET OFF CACHE BOOL "" FORCE)
    set(OD_ENABLE_MODS OFF CACHE BOOL "" FORCE)
    set(OD_ENABLE_SHAPING OFF CACHE BOOL "" FORCE)
    message(STATUS "OD_SCRATCH: the headless server only; build the OpenDoctrinesServer target")
endif()

# ── THE NINTENDO WII ──
#
# Homebrew, built with devkitPPC and libogc (devkitPro's Wii.cmake sets
# NINTENDO_WII) and started from the Homebrew Channel. As DOS: raylib on rlsw
# with a platform layer of the game's own, src/platform/wii/rcore_wii.c --
# the video interface's framebuffer, the Wii Remote's pointer as the mouse, a
# USB keyboard if there is one -- because the Wii's GPU is not OpenGL. raylib's
# audio module is left out (miniaudio has no Wii backend) as on DOS.
#
# 88 MB of memory in all, so worlds load at 1/8 resolution (OD_MAP_DIVISOR,
# src/map/RasterScale.h). Threads work (libogc's pthreads); the network is off
# for now (libogc's sockets want net_init first); mods are off (no WAMR
# platform layer); no HarfBuzz.
if(NINTENDO_WII)
    set(od_wii_default ON)
else()
    set(od_wii_default OFF)
endif()
option(OD_WII "Build for the Nintendo Wii (devkitPPC/libogc): rlsw on the video interface's framebuffer, Wii Remote pointer" ${od_wii_default})
if(OD_WII)
    set(OD_SOFTWARE_RENDER ON CACHE BOOL "" FORCE)
    set(OD_DESKTOP_SDL OFF CACHE BOOL "" FORCE)
    set(OD_ENABLE_NET OFF CACHE BOOL "" FORCE)
    set(OD_ENABLE_MODS OFF CACHE BOOL "" FORCE)
    set(OD_ENABLE_SHAPING OFF CACHE BOOL "" FORCE)
    set(OD_MAP_DIVISOR 8 CACHE STRING "Load worlds at 1/N raster resolution: 1, 2, 4 or 8" FORCE)
    # libogc's pthreads live in libogc itself, which every Wii program links;
    # the stock FindThreads would go looking for a -pthread flag it has none of.
    list(PREPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake/dos")
    message(STATUS "OD_WII: raylib on rlsw and the game's Wii platform layer; worlds at 1/8")
endif()
# ── THE NINTENDO 3DS ──
#
# Homebrew (.3dsx), built with devkitARM and libctru (devkitPro's 3DS.cmake
# sets NINTENDO_3DS) and started from the Homebrew Launcher. As the Wii: rlsw
# and a platform layer of the game's own, src/platform/3ds/rcore_3ds.c. The
# game draws 640x480, which neither screen is, so the top screen shows all of
# it at half size and the bottom screen a full-size window of it to read and
# touch, around the cursor.
#
# For the New 3DS (124 MB for applications; the original model's 64 MB is not
# enough for a world even at 1/8). Single-threaded, as on DOS: the AI's
# learning thread and the audio pump would share an 804 MHz ARM11 with the
# game, and libctru's threads start with stacks a fraction of a desktop's.
# Network, mods, HarfBuzz and audio off, as on the Wii.
if(NINTENDO_3DS)
    set(od_3ds_default ON)
else()
    set(od_3ds_default OFF)
endif()
option(OD_3DS "Build for the Nintendo 3DS (devkitARM/libctru): rlsw on both screens, stylus and Circle Pad" ${od_3ds_default})
if(OD_3DS)
    set(OD_SOFTWARE_RENDER ON CACHE BOOL "" FORCE)
    set(OD_DESKTOP_SDL OFF CACHE BOOL "" FORCE)
    set(OD_ENABLE_NET OFF CACHE BOOL "" FORCE)
    set(OD_ENABLE_MODS OFF CACHE BOOL "" FORCE)
    set(OD_ENABLE_SHAPING OFF CACHE BOOL "" FORCE)
    set(OD_MAP_DIVISOR 8 CACHE STRING "Load worlds at 1/N raster resolution: 1, 2, 4 or 8" FORCE)
    # libctru's pthreads are in libctru itself; see OD_WII.
    list(PREPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake/dos")
    message(STATUS "OD_3DS: raylib on rlsw and the game's 3DS platform layer; worlds at 1/8, single-threaded")
endif()
# ── RISC OS ──
#
# RISC OS 5 (a Raspberry Pi, or any ARMv7 machine it runs on), cross-compiled
# with GCCSDK's GCC 10.2 and UnixLib (arm-riscos-gnueabihf) from the
# riscos-crossdev image. As DOS: raylib on rlsw with a platform layer of the
# game's own, src/platform/riscos/rcore_riscos.c -- a full-screen mode set
# through OS_ScreenMode, OS_Mouse, INKEY scans and the keyboard buffer --
# because RISC OS has no OpenGL to count on. A single-tasking program, as games
# on RISC OS are: the desktop pauses while it runs.
#
# Worlds at 1/2 resolution (a full one peaks near 700 MB, more than an
# application slot holds; 1/2 peaks near 230). Single-threaded: UnixLib's
# threads are switched on a timer, under one RISC OS task. Network, mods,
# HarfBuzz and audio off for now.
od_contains_any(_od_cc_riscos "${CMAKE_C_COMPILER}" riscos)
if(CMAKE_SYSTEM_NAME STREQUAL "RISCOS" OR _od_cc_riscos)
    set(od_riscos_default ON)
else()
    set(od_riscos_default OFF)
endif()
option(OD_RISCOS "Build for RISC OS 5 (GCCSDK): rlsw full-screen, OS_Mouse and INKEY input" ${od_riscos_default})
if(OD_RISCOS)
    set(OD_SOFTWARE_RENDER ON CACHE BOOL "" FORCE)
    set(OD_DESKTOP_SDL OFF CACHE BOOL "" FORCE)
    set(OD_ENABLE_NET OFF CACHE BOOL "" FORCE)
    set(OD_ENABLE_MODS OFF CACHE BOOL "" FORCE)
    set(OD_ENABLE_SHAPING OFF CACHE BOOL "" FORCE)
    set(OD_MAP_DIVISOR 2 CACHE STRING "Load worlds at 1/N raster resolution: 1, 2, 4 or 8" FORCE)
    # UnixLib's pthreads are in UnixLib itself; see OD_WII.
    list(PREPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake/dos")
    message(STATUS "OD_RISCOS: raylib on rlsw and the game's RISC OS platform layer; worlds at 1/2, single-threaded")
endif()
if(OD_SOFTWARE_RENDER)
    set(OPENGL_VERSION "Software" CACHE STRING "raylib renderer: rlsw software rasteriser" FORCE)
endif()
option(OD_DESKTOP_SDL "Build the desktop game on raylib's SDL backend (real touch input), SDL3 built from source" ${od_desktop_sdl_default})

# ── EXPERIMENTAL: THE NATIVE GRAPHICS API THROUGH ANGLE ──
#
# raylib draws through OpenGL, which macOS has deprecated and runs on Metal
# anyway, and which Windows drivers serve unevenly. OD_ANGLE builds raylib for
# OpenGL ES 2.0 -- the dialect the web and Android builds already use, shaders
# included -- and runs it on ANGLE, which translates GLES to the platform's own
# API: Metal on macOS, Direct3D 11 or Vulkan on Windows. No draw call in the
# game changes. OD_ANGLE_BACKEND picks ANGLE's backend at run time
# (tools/patch_raylib_angle.py).
#
# ANGLE comes from tools/data/angle.json's pinned bundle (tools/fetch_angle.py)
# unless OD_ANGLE_DIR names a folder of your own. GLFW only, for now: SDL3 can
# create the same context, but it has no switch for ANGLE's backend.
option(OD_ANGLE "EXPERIMENTAL: render through ANGLE (GLES 2 on Metal/D3D11/Vulkan) instead of desktop OpenGL" OFF)
set(OD_ANGLE_DIR "" CACHE PATH "Folder with ANGLE's libEGL and libGLESv2 (default: the pinned bundle, fetched)")
if(OD_ANGLE AND OD_DESKTOP_SDL)
    message(FATAL_ERROR "OD_ANGLE needs raylib's GLFW backend: configure with -DOD_DESKTOP_SDL=OFF")
endif()

set(od_system_raylib_ok TRUE)
if(APPLE AND CMAKE_OSX_ARCHITECTURES AND
   NOT CMAKE_OSX_ARCHITECTURES STREQUAL CMAKE_HOST_SYSTEM_PROCESSOR)
set(od_system_raylib_ok FALSE)
    message(STATUS "raylib: targeting ${CMAKE_OSX_ARCHITECTURES} on a "
                   "${CMAKE_HOST_SYSTEM_PROCESSOR} host, so building from source "
                   "instead of using a host-architecture system copy")
endif()

# AND ALWAYS, because the shipped audio needs a decoder fix.
#
# data/audio is optimised with OptiVorbis, which emits a codebook with no
# entries -- valid Vorbis that libvorbis and ffmpeg both read, and that
# stb_vorbis refuses with VORBIS_outofmem because it treats a zero-size
# allocation as a failed one. tools/patch_raylib_vorbis.py fixes that in two
# lines, and it can only reach a raylib THIS build compiled.
#
# A system raylib would be a decoder without the fix, and the symptom is not
# subtle-but-tolerable: it is a game with no music and no sound effects, on a
# developer's machine only, while CI (which has no system raylib and so always
# built from source) stays green. That failure is worth more than the minutes
# of build time this costs.
set(od_system_raylib_ok FALSE)

if(od_system_raylib_ok)
    find_package(raylib 6.2 QUIET)
endif()
if(NOT raylib_FOUND)
    message(STATUS "raylib not found system-wide, fetching via FetchContent...")
    include(FetchContent)
    set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(BUILD_GAMES    OFF CACHE BOOL "" FORCE)
    set(SUPPORT_FILEFORMAT_JPG OFF CACHE BOOL "" FORCE)
set(OD_WEB_INITIAL_MEMORY "512MB" CACHE STRING
    "Emscripten INITIAL_MEMORY. 512MB suits a desktop tab; 64MB is what a phone will grant.")
set(OD_WEB_ASYNCIFY_STACK "1048576" CACHE STRING
    "Emscripten ASYNCIFY_STACK_SIZE. Overflow aborts the module with a bare wasm trap.")
set(OD_WEB_STACK_SIZE "4194304" CACHE STRING
    "Emscripten STACK_SIZE. The default is 64 KB and a turn does not fit in it.")
set(OD_WEB_MAXIMUM_MEMORY "4GB" CACHE STRING
    "Emscripten MAXIMUM_MEMORY. 2GB or less for iOS Safari, which may refuse to reserve more.")

    if(EMSCRIPTEN)
        set(PLATFORM "Web" CACHE STRING "raylib platform for Emscripten" FORCE)
    endif()

    # ── A HEADLESS RENDER OF THE REAL GAME, NO DISPLAY SERVER ──
    #
    # OD_HEADLESS_SDL builds raylib against its SDL backend instead of GLFW.
    # SDL has an "offscreen" video driver that creates a GL context with no X,
    # no Wayland, no window -- so the game's OWN renderer runs headless, which
    # GLFW cannot do (it needs a display to put a window on) and which Xvfb
    # fakes at the cost of an X server that is not always easy to raise, as the
    # FreeBSD xkb failure showed.
    #
    # This is a SEPARATE build configuration -- a build tree is one backend or
    # the other -- and it is off by default: the shipped desktop game is GLFW,
    # exactly as before. The headless binary is a CI and porting instrument,
    # run with SDL_VIDEODRIVER=offscreen (the game sets it itself when it finds
    # no display; see Game::init). The approach was proven before the plumbing:
    # SDL's offscreen driver gives a GL 4.5 llvmpipe context on a Debian guest
    # with DISPLAY unset, and the game is pure raylib API, so its backend is a
    # build switch rather than a code change.
    if(OD_DOS OR OD_UEFI OR OD_WII OR OD_3DS OR OD_RISCOS OR OD_RTEMS OR OD_SCRATCH)
        set(PLATFORM "Memory" CACHE STRING "raylib platform: memory framebuffer, replaced by the game's own layer" FORCE)
    endif()
    if(OD_HEADLESS_SDL)
        set(PLATFORM "SDL" CACHE STRING "raylib platform: SDL backend for headless" FORCE)
        message(STATUS "OD_HEADLESS_SDL: raylib on its SDL backend (headless offscreen GL)")
    endif()

    # ── SDL3 FROM SOURCE, STATIC (see OD_DESKTOP_SDL above) ──
    #
    # Built here first, so that SDL3::SDL3 exists when raylib configures:
    # raylib 6's CMake takes that target as it is (USING_SDL3_PROJECT) and
    # never goes looking for a system SDL. SDL3 rather than SDL2: raylib 6's
    # GetWindowScaleDPI is a stub on SDL2, and SDL3 makes a Windows build
    # per-monitor DPI aware by default.
    #
    # Audio is left out: raylib plays sound through miniaudio and initialises
    # only SDL's video, events and game-controller subsystems.
    #
    # CMP0091 NEW for SDL's own scope too. SDL's CMakeLists asks for an older
    # minimum, which would put it back on the default /MD runtime while the
    # game is /MT (CMAKE_MSVC_RUNTIME_LIBRARY above) -- the LNK2038 mismatch
    # Unifico's CMakeLists describes, one object at a time.
    # ── EXCEPT ON HAIKU, WHICH USES ITS OWN ──
    #
    # HaikuPorts' libsdl3 carries a Haiku fix upstream does not have yet: its
    # display-mode query frees an uninitialised pointer when the screen has no
    # mode list -- a VESA or VM framebuffer, which is where a lot of Haiku
    # runs. So on Haiku SDL3 is the system package (pkgman install libsdl3),
    # found by its own CMake config; raylib takes the SDL3::SDL3 target it
    # defines exactly as it takes the one built below.
    #
    # Where the system has none (HaikuPorts did not offer it for every
    # release), SDL3 is built from source as everywhere else, and says so:
    # that copy lacks the fix above.
    # The SDL target the game and its tests link: SDL3 everywhere but
    # SerenityOS (below).
    set(OD_SDL_TARGET SDL3::SDL3)
    if(OD_DESKTOP_SDL AND HAIKU)
        find_package(SDL3 CONFIG QUIET)
    endif()
    if(OD_DESKTOP_SDL AND HAIKU AND SDL3_FOUND)
        set(PLATFORM "SDL" CACHE STRING "raylib platform: SDL3 desktop backend" FORCE)
        message(STATUS "OD_DESKTOP_SDL: raylib on the system SDL3 ${SDL3_VERSION} (Haiku)")
    elseif(OD_DESKTOP_SDL AND CMAKE_SYSTEM_NAME STREQUAL "SerenityOS")
        # ── SERENITYOS: ITS OWN SDL2 ──
        #
        # The SDL2 port (Ports/SDL2, installed into the sysroot) is the one
        # with a SerenityOS video driver; SDL3 has none. raylib 6 takes an
        # SDL2::SDL2 target the same way it takes SDL3's, and on SDL2 its own
        # SDL_Init check is right, so the game's SDL3 pre-check is left out
        # (OD_SDL2, see Game::init).
        set(PLATFORM "SDL" CACHE STRING "raylib platform: SDL2 desktop backend" FORCE)
        find_package(SDL2 REQUIRED CONFIG)
        if(NOT TARGET SDL2::SDL2 AND TARGET SDL2::SDL2-shared)
            add_library(SDL2::SDL2 ALIAS SDL2::SDL2-shared)
        endif()
        set(OD_SDL_TARGET SDL2::SDL2)
        message(STATUS "OD_DESKTOP_SDL: raylib on the system SDL2 ${SDL2_VERSION} (SerenityOS)")
    elseif(OD_DESKTOP_SDL)
        if(HAIKU)
            message(WARNING "Haiku: no system SDL3 (pkgman install libsdl3_devel); building it "
                            "from source, without HaikuPorts' fix for screens with no mode list")
        endif()
        set(PLATFORM "SDL" CACHE STRING "raylib platform: SDL3 desktop backend" FORCE)
        set(CMAKE_POLICY_DEFAULT_CMP0091 NEW)
        set(SDL_SHARED OFF CACHE BOOL "" FORCE)
        set(SDL_STATIC ON CACHE BOOL "" FORCE)
        if(NOT VITA)
            set(SDL_STATIC_PIC ON CACHE BOOL "" FORCE)
        endif()
        set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
        set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
        set(SDL_INSTALL OFF CACHE BOOL "" FORCE)
        set(SDL_UNINSTALL OFF CACHE BOOL "" FORCE)
        set(SDL_AUDIO OFF CACHE BOOL "" FORCE)
        # SDL3 stops the configure on any X11 extension it cannot find rather
        # than quietly building without it. XScreenSaver is the one a stock
        # runner lacks headers for, and SDL inhibits the screensaver over D-Bus
        # anyway; the rest (XInput2 for touch, XFixes, Xrandr) are in the
        # Linux build deps.
        set(SDL_X11_XSCRNSAVER OFF CACHE BOOL "" FORCE)
        set(SDL_X11_XTEST OFF CACHE BOOL "" FORCE)
        FetchContent_Declare(SDL3
            GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
            GIT_TAG release-3.4.18
            GIT_SHALLOW TRUE)
        FetchContent_MakeAvailable(SDL3)
        if(NOT TARGET SDL3::SDL3)
            add_library(SDL3::SDL3 ALIAS SDL3-static)
        endif()
        message(STATUS "OD_DESKTOP_SDL: raylib on SDL3 (release-3.4.18, static)")
    endif()
    if(OD_ANGLE)
        set(OPENGL_VERSION "ES 2.0" CACHE STRING "raylib GL dialect: GLES 2 for ANGLE" FORCE)
    endif()
    FetchContent_Declare(raylib
        GIT_REPOSITORY https://github.com/raysan5/raylib.git
        GIT_TAG 6.2
    )
    FetchContent_MakeAvailable(raylib)
    # rcore.c includes rlgl.h before it turns PLATFORM_DESKTOP into
    # PLATFORM_DESKTOP_GLFW, and rlgl.h needs the latter to load GLES through
    # its own glad rather than look for system <GLES2/gl2.h>. Desktop GL never
    # asks; GLES on desktop does. Empty, as rcore.c defines it, so the later
    # #define is not a redefinition.
    if(OD_ANGLE AND TARGET raylib)
        target_compile_definitions(raylib PRIVATE PLATFORM_DESKTOP_GLFW=)
    endif()
    # Haiku's pthreads have no pthread_attr_setinheritsched, which miniaudio
    # calls (it guards the call for BeOS, not Haiku): src/platform/haiku/
    # pthread_compat.h stands in for it.
    # devkitPro's newlib makes uint32_t an unsigned long, so rlsw's GLuint
    # pointers and the unsigned int pointers rlgl hands them differ in type
    # though not in size (both 32 bits); GCC 14 made that an error.
    od_starts_with_any(_od_sys_nintendo "${CMAKE_SYSTEM_NAME}" Nintendo)
    if(_od_sys_nintendo AND TARGET raylib)
        target_compile_options(raylib PRIVATE -Wno-error=incompatible-pointer-types)
    endif()
    if(CMAKE_SYSTEM_NAME STREQUAL "SerenityOS" AND TARGET raylib)
        target_compile_options(raylib PRIVATE
            "SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/src/platform/serenity/raylib_compat.h")
    endif()
    if(HAIKU AND TARGET raylib)
        # A header, not -D: CMake drops function-style definitions.
        target_compile_options(raylib PRIVATE
            "SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/src/platform/haiku/pthread_compat.h")
    endif()
    set(raylib_LIBRARY raylib)
    # The Vita has no dlopen, and miniaudio reaches for it on anything it
    # takes to be POSIX. None of the backends it would load exist there.
    if(VITA)
        target_compile_definitions(raylib PRIVATE MA_NO_RUNTIME_LINKING)
    endif()

    # DOS: the game's platform layer in place of raylib's memory platform, and
    # no audio module (see OD_DOS above). Copied, not patched: the file is the
    # game's, whole, and a build tree configured for DOS is only ever DOS.
    if(OD_DOS)
        configure_file("${CMAKE_CURRENT_SOURCE_DIR}/src/platform/dos/rcore_dos.c"
                       "${raylib_SOURCE_DIR}/src/platforms/rcore_memory.c" COPYONLY)
        file(WRITE "${raylib_SOURCE_DIR}/src/raudio.c"
             "// OD_DOS: no audio device; src/platform/dos/NoAudio.cpp answers raylib's audio API.\n")
        if(DJGPP)
            target_compile_options(raylib PRIVATE
                -include${CMAKE_CURRENT_SOURCE_DIR}/src/platform/dos/DosCompat.h)
        endif()
        message(STATUS "raylib: DOS platform layer in place of platforms/rcore_memory.c; raudio left out")
    endif()
    # UEFI's (see OD_UEFI above). efi.h is on raylib's include path for it.
    if(OD_UEFI)
        configure_file("${CMAKE_CURRENT_SOURCE_DIR}/src/platform/uefi/rcore_uefi.c"
                       "${raylib_SOURCE_DIR}/src/platforms/rcore_memory.c" COPYONLY)
        file(WRITE "${raylib_SOURCE_DIR}/src/raudio.c"
             "// OD_UEFI: no audio device; src/platform/dos/NoAudio.cpp answers raylib's audio API.\n")
        target_include_directories(raylib PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src/platform/uefi")
        target_compile_definitions(raylib PRIVATE OD_UEFI_TARGET=1)
        message(STATUS "raylib: UEFI platform layer in place of platforms/rcore_memory.c; raudio left out")
    endif()
    # The Wii's, the same way (see OD_WII above).
    if(OD_WII)
        configure_file("${CMAKE_CURRENT_SOURCE_DIR}/src/platform/wii/rcore_wii.c"
                       "${raylib_SOURCE_DIR}/src/platforms/rcore_memory.c" COPYONLY)
        file(WRITE "${raylib_SOURCE_DIR}/src/raudio.c"
             "// OD_WII: no audio backend; src/platform/dos/NoAudio.cpp answers raylib's audio API.\n")
        message(STATUS "raylib: Wii platform layer in place of platforms/rcore_memory.c; raudio left out")
    endif()
    # And the 3DS's (see OD_3DS above).
    if(OD_3DS)
        configure_file("${CMAKE_CURRENT_SOURCE_DIR}/src/platform/3ds/rcore_3ds.c"
                       "${raylib_SOURCE_DIR}/src/platforms/rcore_memory.c" COPYONLY)
        file(WRITE "${raylib_SOURCE_DIR}/src/raudio.c"
             "// OD_3DS: no audio backend; src/platform/dos/NoAudio.cpp answers raylib's audio API.\n")
        message(STATUS "raylib: 3DS platform layer in place of platforms/rcore_memory.c; raudio left out")
    endif()
    # And RISC OS's (see OD_RISCOS above).
    if(OD_RISCOS)
        configure_file("${CMAKE_CURRENT_SOURCE_DIR}/src/platform/riscos/rcore_riscos.c"
                       "${raylib_SOURCE_DIR}/src/platforms/rcore_memory.c" COPYONLY)
        file(WRITE "${raylib_SOURCE_DIR}/src/raudio.c"
             "// OD_RISCOS: no audio backend yet; src/platform/dos/NoAudio.cpp answers raylib's audio API.\n")
        message(STATUS "raylib: RISC OS platform layer in place of platforms/rcore_memory.c; raudio left out")
    endif()

    # See tools/patch_raylib_vorbis.py. FATAL, not a warning: shipping optimised
    # audio against an unpatched decoder produces a silent game and nothing else
    # in the build would notice.
    find_package(Python3 COMPONENTS Interpreter QUIET)
    set(od_vorbis_src "${raylib_SOURCE_DIR}/src/external/stb_vorbis.c")
    if(NOT Python3_Interpreter_FOUND)
        message(FATAL_ERROR
            "Python 3 is needed to patch raylib's stb_vorbis. Without it the "
            "build would produce a game that cannot decode its own audio.")
    endif()
    execute_process(
        COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tools/patch_raylib_vorbis.py"
                "${od_vorbis_src}"
        RESULT_VARIABLE od_vorbis_rc
        OUTPUT_VARIABLE od_vorbis_out
        ERROR_VARIABLE  od_vorbis_err)
    if(NOT od_vorbis_rc EQUAL 0)
        message(FATAL_ERROR "Could not patch raylib's stb_vorbis:\n${od_vorbis_err}")
    endif()
    string(STRIP "${od_vorbis_out}" od_vorbis_out)
    message(STATUS "raylib: ${od_vorbis_out}")

    # Every platform. See tools/patch_raylib_default_font.py. Adds a
    # SetFontDefault() the game links against to offer a readable vector font in
    # place of raylib's bitmap for DrawText. FATAL: the game declares and calls
    # the symbol, so an unpatched rtext.c is a link error, and naming the cause
    # here beats a wall of undefined-symbol output.
    set(od_deffont_src "${raylib_SOURCE_DIR}/src/rtext.c")
    execute_process(
        COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tools/patch_raylib_default_font.py"
                "${od_deffont_src}"
        RESULT_VARIABLE od_deffont_rc
        OUTPUT_VARIABLE od_deffont_out
        ERROR_VARIABLE  od_deffont_err)
    if(NOT od_deffont_rc EQUAL 0)
        message(FATAL_ERROR "Could not patch raylib's default font:\n${od_deffont_err}")
    endif()
    string(STRIP "${od_deffont_out}" od_deffont_out)
    message(STATUS "raylib: ${od_deffont_out}")

    # Every platform with a real raudio.c. See tools/patch_raylib_audio_device.py:
    # the Audio settings' output and backend choice, and miniaudio's own log,
    # which raylib builds and never registers. FATAL for the same reason as the
    # font: the game declares and calls what it adds.
    execute_process(
        COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tools/patch_raylib_audio_device.py"
                "${raylib_SOURCE_DIR}/src/raudio.c"
        RESULT_VARIABLE od_audiodev_rc
        OUTPUT_VARIABLE od_audiodev_out
        ERROR_VARIABLE  od_audiodev_err)
    if(NOT od_audiodev_rc EQUAL 0)
        message(FATAL_ERROR "Could not patch raylib's audio device choice:\n${od_audiodev_err}")
    endif()
    string(STRIP "${od_audiodev_out}" od_audiodev_out)
    message(STATUS "raylib: ${od_audiodev_out}")

    # OD_ANGLE only. See tools/patch_raylib_angle.py.
    if(OD_ANGLE)
        execute_process(
            COMMAND "${Python3_EXECUTABLE}"
                    "${CMAKE_CURRENT_SOURCE_DIR}/tools/patch_raylib_angle.py"
                    "${raylib_SOURCE_DIR}"
            RESULT_VARIABLE od_angle_rc
            OUTPUT_VARIABLE od_angle_out
            ERROR_VARIABLE  od_angle_err)
        if(NOT od_angle_rc EQUAL 0)
            message(FATAL_ERROR "Could not patch raylib for ANGLE:\n${od_angle_err}")
        endif()
        string(STRIP "${od_angle_out}" od_angle_out)
        message(STATUS "raylib: ${od_angle_out}")
    endif()

    # Web only. See tools/patch_raylib_web_dpi.py. FATAL for the same reason as
    # the vorbis patch: an unpatched web resize callback silently ships the
    # zoomed-in, blurry mobile UI this fixes, and nothing else in the build
    # would catch it.
    if(EMSCRIPTEN)
        set(od_webdpi_src "${raylib_SOURCE_DIR}/src/platforms/rcore_web.c")
        execute_process(
            COMMAND "${Python3_EXECUTABLE}"
                    "${CMAKE_CURRENT_SOURCE_DIR}/tools/patch_raylib_web_dpi.py"
                    "${od_webdpi_src}"
            RESULT_VARIABLE od_webdpi_rc
            OUTPUT_VARIABLE od_webdpi_out
            ERROR_VARIABLE  od_webdpi_err)
        if(NOT od_webdpi_rc EQUAL 0)
            message(FATAL_ERROR "Could not patch raylib's web canvas sizing:\n${od_webdpi_err}")
        endif()
        string(STRIP "${od_webdpi_out}" od_webdpi_out)
        message(STATUS "raylib: ${od_webdpi_out}")
    endif()

    # Software rendering only. See tools/patch_raylib_sw_readback.py. FATAL as
    # the others: unpatched, every screen readback in that build is upside down
    # with red and blue swapped, and nothing else would notice.
    if(OD_SOFTWARE_RENDER)
        set(od_swread_src "${raylib_SOURCE_DIR}/src/rlgl.h")
        execute_process(
            COMMAND "${Python3_EXECUTABLE}"
                    "${CMAKE_CURRENT_SOURCE_DIR}/tools/patch_raylib_sw_readback.py"
                    "${od_swread_src}"
            RESULT_VARIABLE od_swread_rc
            OUTPUT_VARIABLE od_swread_out
            ERROR_VARIABLE  od_swread_err)
        if(NOT od_swread_rc EQUAL 0)
            message(FATAL_ERROR "Could not patch raylib's software readback:\n${od_swread_err}")
        endif()
        string(STRIP "${od_swread_out}" od_swread_out)
        message(STATUS "raylib: ${od_swread_out}")
    endif()
endif()

# --- Complex text shaping (HarfBuzz) ---
#
# OPTIONAL, AND THE GAME MUST BUILD WITHOUT IT, for the same reason the mod
# runtime is optional: a machine that cannot fetch it still has to compile.
# Without shaping, Devanagari falls back to unshaped glyphs -- readable, and
# visibly wrong at every conjunct -- and the language picker says so rather
# than pretending otherwise.
#
# WHY IT IS NEEDED AT ALL. Latin, Cyrillic, Greek and CJK can be drawn by
# putting one glyph after another. Arabic cannot, and is handled in
# src/i18n/Arabic.cpp by substituting the presentation forms the font already
# carries. Devanagari cannot either, and has no such shortcut: क् + ष is one
# glyph, formed by a GSUB lookup, and no table of substitutions can stand in
# for running the lookups. That is what HarfBuzz is for.
option(OD_ENABLE_SHAPING "Build with HarfBuzz complex-text shaping" ON)

# THE PINNED COPY IS THE DEFAULT, not whatever the machine happens to have.
#
# Shaping decides which glyphs get drawn, so two HarfBuzz versions can render
# the same string differently -- and this repo's Devanagari screenshots are how
# that rendering is checked. A build that silently picked up Homebrew's 14.2.1
# on one machine and the pinned 10.1.0 in CI would make those pictures mean
# nothing. Same reasoning as mbedtls and WAMR, which are pinned here too.
#
# -DOD_SYSTEM_HARFBUZZ=ON opts into the system copy, for distribution packagers
# who need every dependency unbundled.
option(OD_SYSTEM_HARFBUZZ "Link the system HarfBuzz instead of the pinned one" OFF)

set(OD_SHAPING_FOUND FALSE)
if(OD_ENABLE_SHAPING)
    if(OD_SYSTEM_HARFBUZZ)
        find_package(harfbuzz CONFIG QUIET)
        if(harfbuzz_FOUND)
            set(OD_SHAPING_FOUND TRUE)
            set(OD_HARFBUZZ_TARGET harfbuzz::harfbuzz)
        else()
            # Homebrew and most Linux distributions ship a .pc but no CMake config.
            find_package(PkgConfig QUIET)
            if(PkgConfig_FOUND)
                pkg_check_modules(HARFBUZZ QUIET IMPORTED_TARGET harfbuzz)
                if(HARFBUZZ_FOUND)
                    set(OD_SHAPING_FOUND TRUE)
                    set(OD_HARFBUZZ_TARGET PkgConfig::HARFBUZZ)
                endif()
            endif()
        endif()
        if(NOT OD_SHAPING_FOUND)
            message(FATAL_ERROR
                "OD_SYSTEM_HARFBUZZ=ON but no system harfbuzz was found. "
                "Install it, or leave the option OFF to use the pinned copy.")
        endif()
    endif()

    if(NOT OD_SHAPING_FOUND)
        include(FetchContent)
        # Built for one job: shape a string. Every optional integration is off,
        # so this pulls in no FreeType, no GLib, no ICU and no Cairo.
        set(HB_HAVE_FREETYPE OFF CACHE BOOL "" FORCE)
        set(HB_HAVE_GLIB     OFF CACHE BOOL "" FORCE)
        set(HB_HAVE_ICU      OFF CACHE BOOL "" FORCE)
        set(HB_HAVE_CORETEXT OFF CACHE BOOL "" FORCE)
        set(HB_HAVE_DIRECTWRITE OFF CACHE BOOL "" FORCE)
        set(HB_BUILD_UTILS   OFF CACHE BOOL "" FORCE)
        set(HB_BUILD_SUBSET  OFF CACHE BOOL "" FORCE)
        FetchContent_Declare(harfbuzz
            GIT_REPOSITORY https://github.com/harfbuzz/harfbuzz.git
            GIT_TAG 10.1.0
        )
        FetchContent_MakeAvailable(harfbuzz)
        if(TARGET harfbuzz)
            set(OD_SHAPING_FOUND TRUE)
            set(OD_HARFBUZZ_TARGET harfbuzz)
            # A fetched dependency is not ours to keep warning-clean. HarfBuzz
            # 10.1.0 trips -Wunused-template inside its own headers under
            # emscripten's clang, and with -Werror in force that fails the web
            # build on code we do not own and cannot patch here.
            if(MSVC)
                target_compile_options(harfbuzz PRIVATE /w)
            else()
                target_compile_options(harfbuzz PRIVATE -w)
            endif()
        endif()
    endif()
endif()

if(OD_SHAPING_FOUND)
    message(STATUS "shaping: HarfBuzz enabled")
else()
    message(STATUS "shaping: DISABLED -- Devanagari will draw unshaped")
endif()

# --- odseal: the sealed integrity dependency ---
#
# Ships as a built archive rather than as source. Every target that links the
# language layer links this, because the language layer calls into it for the
# glyph coverage the atlas is built from.
#
# HOW A CLONE BUILDS. Two ways, checked in this order:
#
#   1. guard/odseal.cpp present -- a maintainer working tree. Built here, with
#      symbols hidden and stripped.
#   2. Otherwise, the prebuilt for this platform under third_party/odseal/.
#
# A prebuilt has to exist for every platform the project ships on, because a
# closed component and a buildable clone are only compatible if the binary is
# provided for the target being built. When neither is available the configure
# stops with the message below rather than letting the build fail later on an
# unresolved od_* symbol, which says nothing about the cause.
set(ODSEAL_DIST ${CMAKE_CURRENT_SOURCE_DIR}/third_party/odseal)

if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/guard/odseal.cpp)
    add_library(odseal STATIC ${CMAKE_CURRENT_SOURCE_DIR}/guard/odseal.cpp)
    target_include_directories(odseal PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/guard)
    # Entry points this archive has and an older prebuilt does not. Callers are
    # compiled against whichever odseal is actually being linked, so a clone
    # building against a prebuilt from before od_t4 existed still builds --
    # it simply does not carry the check. Refreshing the prebuilts (see
    # docs/odseal.md) is what turns it on for every platform.
    target_compile_definitions(odseal PUBLIC OD_HAS_T4 OD_HAS_P2)
    # PIC everywhere it works, but NOT on the Vita: its loader has no GOT and
    # vita-elf-create rejects the R_ARM_BASE_PREL a PIC object emits ("Invalid
    # relocation type 25"). The shipped Vita build links the prebuilt archive
    # (already position-dependent); this keeps a maintainer's from-source Vita
    # build working too.
    if(NOT VITA)
        set_target_properties(odseal PROPERTIES POSITION_INDEPENDENT_CODE ON)
    endif()
    if(NOT MSVC)
        target_compile_options(odseal PRIVATE
            -O3 -fvisibility=hidden -fno-rtti -fomit-frame-pointer)
        # NOT UNDER EMSCRIPTEN, and this one bites silently.
        #
        # CMAKE_STRIP in a web build is the HOST strip -- /usr/bin/strip on a
        # Mac -- and running it over an archive of wasm objects rewrites the
        # archive into a macOS "random library". wasm-ld then refuses it with
        # "truncated or malformed archive", nowhere near the actual cause, and
        # the `|| true` means the step that broke it reported success. The web
        # build could not link at all until this was guarded.
        if(NOT EMSCRIPTEN)
            add_custom_command(TARGET odseal POST_BUILD
                COMMAND ${CMAKE_STRIP} -x $<TARGET_FILE:odseal> || true
                VERBATIM)
        endif()
    endif()
    message(STATUS "odseal: built from source (maintainer tree)")
else()
    # Which prebuilt this platform needs.
    if(ANDROID)
        set(ODSEAL_PLATFORM "android-${CMAKE_ANDROID_ARCH_ABI}")
        set(ODSEAL_LIBNAME  "libodseal.a")
    elseif(EMSCRIPTEN)
        set(ODSEAL_PLATFORM "web-wasm32")
        set(ODSEAL_LIBNAME  "libodseal.a")
    elseif(VITA)
        # VitaSDK's toolchain calls the system Generic, so it would otherwise
        # fall through to "unknown". One CPU (Cortex-A9), one archive.
        set(ODSEAL_PLATFORM "vita-arm")
        set(ODSEAL_LIBNAME  "libodseal.a")
    elseif(OD_RISCOS)
        # RISC OS: GCCSDK's arm-riscos-gnueabihf gcc, its default ARMv7 and VFP.
        set(ODSEAL_PLATFORM "riscos-arm")
        set(ODSEAL_LIBNAME  "libodseal.a")
    elseif(NINTENDO_3DS)
        # The 3DS: devkitARM's arm-none-eabi gcc for the ARM11 MPCore (armv6k,
        # hard float), the one CPU every model has.
        set(ODSEAL_PLATFORM "3ds-arm")
        set(ODSEAL_LIBNAME  "libodseal.a")
    elseif(NINTENDO_WII)
        # The Wii: devkitPPC's powerpc-eabi gcc, Broadway (750CL), big-endian.
        set(ODSEAL_PLATFORM "wii-ppc")
        set(ODSEAL_LIBNAME  "libodseal.a")
    elseif(OD_RTEMS_TARGET)
        # RTEMS 6 on aarch64: the BSP's Cortex-A53, LP64 (cmake/rtems).
        set(ODSEAL_PLATFORM "rtems-aarch64")
        set(ODSEAL_LIBNAME  "libodseal.a")
    elseif(OD_UEFI_TARGET)
        # UEFI: x86-64 bare metal, PIC and no red zone (cmake/uefi).
        set(ODSEAL_PLATFORM "uefi-x86_64")
        set(ODSEAL_LIBNAME  "libodseal.a")
    elseif(DJGPP)
        # DOS: one CPU target, the 32-bit protected-mode code DJGPP emits
        # (i586-pc-msdosdjgpp, which runs on a 386 with the default flags).
        set(ODSEAL_PLATFORM "dos-i586")
        set(ODSEAL_LIBNAME  "libodseal.a")
    elseif(APPLE)
        set(ODSEAL_PLATFORM "macos-universal")
        set(ODSEAL_LIBNAME  "libodseal.a")
    elseif(MSVC)
        # By the COMPILER's architecture, not the machine's. This was a fixed
        # "windows-x86_64", so a 32-bit (-A Win32) or Arm (-A ARM64) build linked
        # the x64 archive and failed at link with unresolved od_* symbols that
        # said nothing about architecture. MSVC reports x64 / X86 / ARM64 here
        # under both the Visual Studio generator and Ninja-with-vcvars.
        string(TOUPPER "${CMAKE_CXX_COMPILER_ARCHITECTURE_ID}" ODSEAL_MSVC_ARCH)
        if(ODSEAL_MSVC_ARCH STREQUAL "ARM64")
            set(ODSEAL_PLATFORM "windows-arm64")
        elseif(ODSEAL_MSVC_ARCH STREQUAL "X86" OR CMAKE_SIZEOF_VOID_P EQUAL 4)
            set(ODSEAL_PLATFORM "windows-x86")
        else()
            set(ODSEAL_PLATFORM "windows-x86_64")
        endif()
        set(ODSEAL_LIBNAME  "odseal.lib")
    elseif(UNIX)
        # The OS name, not a hardcoded "linux-". FreeBSD and OpenBSD reach
        # this branch too, and used to ask for
        # third_party/odseal/linux-aarch64 on a machine that is not Linux and
        # could not have linked it if it were there -- a confusing way to fail,
        # because the path named a platform the build was not running on.
        string(TOLOWER "${CMAKE_SYSTEM_NAME}" ODSEAL_OS)
        set(ODSEAL_ARCH "${CMAKE_SYSTEM_PROCESSOR}")
        # A 32-BIT BUILD ON A 64-BIT KERNEL. CMAKE_SYSTEM_PROCESSOR follows
        # `uname -m`, which names the KERNEL: `gcc -m32` on an x86_64 host says
        # x86_64, and Raspberry Pi OS's 32-bit userland on its 64-bit kernel says
        # aarch64. Both would pick a 64-bit archive a 32-bit link cannot use. The
        # pointer size is the compiler's own answer, so it decides; the names are
        # the ones a native 32-bit `uname -m` gives (i686, armv7l).
        if(CMAKE_SIZEOF_VOID_P EQUAL 4)
            set(_od_x86_names x86_64 amd64 i386 i486 i586 i686 x86)
            set(_od_arm_names aarch64 arm64 armhf arm)
            od_starts_with_any(_od_armv78 "${ODSEAL_ARCH}" armv7 armv8)
            if(ODSEAL_ARCH IN_LIST _od_x86_names)
                set(ODSEAL_ARCH "i686")
            elseif(ODSEAL_ARCH IN_LIST _od_arm_names OR _od_armv78)
                set(ODSEAL_ARCH "armv7l")
            endif()
        endif()
        # THE BSDs, NAMED ONE WAY. CMake asks each BSD differently -- `uname -p`
        # on FreeBSD and NetBSD, `arch -s` on OpenBSD -- and the answers do not
        # agree: FreeBSD and OpenBSD say amd64 where NetBSD says x86_64, and
        # all three say aarch64 for 64-bit Arm. So x86-64 is amd64 on every
        # BSD, which is what the existing freebsd-amd64 and openbsd-amd64
        # archives are called, and Arm is aarch64 whichever way it was asked.
        set(_od_os_tail "")
        string(LENGTH "${ODSEAL_OS}" _od_os_len)
        if(_od_os_len GREATER_EQUAL 3)
            math(EXPR _od_os_len "${_od_os_len} - 3")
            string(SUBSTRING "${ODSEAL_OS}" ${_od_os_len} 3 _od_os_tail)
        endif()
        # DragonFly is a BSD whose name does not say so (CMake calls it
        # DragonFly), and it names x86-64 the FreeBSD way, so it gets the same
        # amd64 archive name: dragonfly-amd64.
        if(_od_os_tail STREQUAL "bsd" OR ODSEAL_OS STREQUAL "dragonfly")
            if(ODSEAL_ARCH STREQUAL "x86_64")
                set(ODSEAL_ARCH "amd64")
            elseif(ODSEAL_ARCH STREQUAL "arm64")
                set(ODSEAL_ARCH "aarch64")
            endif()
        endif()
        # ILLUMOS. CMake names it by `uname -s`, SunOS, and asks `uname -p` for
        # the processor -- which is i386 on every x86 illumos machine, 64-bit
        # kernel and 64-bit build included. So the pointer size decides here
        # too, and the OS is called illumos: OpenIndiana and OmniOS are what
        # the archive is built and tested on, and Oracle Solaris, which also
        # says SunOS, is not.
        # MIDNIGHTBSD is a FreeBSD fork that names itself (GhostBSD, HardenedBSD
        # and the rest say FreeBSD and need nothing). The archive is a static
        # library whose only outside references are libc's, which MidnightBSD
        # kept, so it links FreeBSD's rather than wait for one of its own.
        # bsd-derivatives.yml is what finds out if that ever stops being true.
        # NEXTBSD likewise: FreeBSD's userland on its own kernel
        # (cmake/platform/Platform/NextBSD.cmake).
        if(ODSEAL_OS STREQUAL "midnightbsd" OR ODSEAL_OS STREQUAL "nextbsd")
            set(ODSEAL_OS "freebsd")
        endif()
        if(ODSEAL_OS STREQUAL "sunos")
            set(ODSEAL_OS "illumos")
            set(_od_x86_names i386 i486 i586 i686 i86pc x86_64 amd64)
            if(CMAKE_SIZEOF_VOID_P EQUAL 8 AND ODSEAL_ARCH IN_LIST _od_x86_names)
                set(ODSEAL_ARCH "amd64")
            endif()
        endif()
        set(ODSEAL_PLATFORM "${ODSEAL_OS}-${ODSEAL_ARCH}")
        set(ODSEAL_LIBNAME  "libodseal.a")
    else()
        set(ODSEAL_PLATFORM "unknown")
        set(ODSEAL_LIBNAME  "libodseal.a")
    endif()
    set(ODSEAL_LIB ${ODSEAL_DIST}/${ODSEAL_PLATFORM}/${ODSEAL_LIBNAME})

    if(NOT EXISTS ${ODSEAL_LIB})
        message(FATAL_ERROR
            "odseal: no prebuilt for this platform and no source to build one.\n"
            "  looked for: ${ODSEAL_LIB}\n"
            "\n"
            "  odseal is a required dependency: the language layer calls into it\n"
            "  for the glyph coverage the font atlas is built from, so the game\n"
            "  cannot render text without it.\n"
            "\n"
            "  If you are building a platform that has no prebuilt committed yet,\n"
            "  that prebuilt has to be produced and added -- see docs/odseal.md.")
    endif()

    add_library(odseal STATIC IMPORTED GLOBAL)
    set_target_properties(odseal PROPERTIES
        IMPORTED_LOCATION ${ODSEAL_LIB}
        INTERFACE_INCLUDE_DIRECTORIES ${ODSEAL_DIST})
    # The committed prebuilts export od_t4 AND the od_p2/od_p3 save-seal cipher
    # as of the rebuild that synced the sealed source, so a clone gets the
    # rule-table check and sealed fog saves too, not only a maintainer tree.
    # The archives, this header and this line move together in one commit --
    # that is what makes the defines safe to set unconditionally here. (Until
    # the prebuilts carried od_p2/od_p3, OD_HAS_P2 was deliberately absent, which
    # is why a clone used to write fog saves unsealed; see docs/odseal.md.)
    target_compile_definitions(odseal INTERFACE OD_HAS_T4 OD_HAS_P2)
    message(STATUS "odseal: prebuilt ${ODSEAL_PLATFORM}")
endif()

# --- Gearbox mod runtime ---
#
# Optional by design. The game must build on a machine that cannot fetch WAMR
# (no network, unsupported target), so a build without it still compiles and
# links -- the mod menu then reports every mod as Failed with a diagnostic
# saying the runtime is unavailable, rather than the build breaking.
#
# WAMR has no platform layer for OpenBSD, NetBSD, DragonFly, illumos, Haiku
# or SerenityOS (its core/shared/platform has freebsd and no other BSD, no
# solaris, haiku or serenity). Those use a layer this project keeps instead,
# cmake/wamr-posix: WAMR's FreeBSD layer is plain POSIX, and WAMR takes a
# platform layer from outside its tree (SHARED_PLATFORM_CONFIG, set below).
if(VITA)
    set(od_mods_default OFF)
else()
    set(od_mods_default ON)
endif()
option(OD_ENABLE_MODS "Build the Gearbox WASM mod runtime" ${od_mods_default})

set(OD_MODS_BACKEND "none")
if(OD_ENABLE_MODS)
    if(EMSCRIPTEN)
        # The web build is itself WASM, so the browser already has a fast
        # sandbox. Using it is what makes hot-loading work on itch.io without
        # a page reload.
        set(OD_MODS_BACKEND "web")
    else()
        include(FetchContent)

        # Interpreter only, and deliberately no libc: WAMR's LIBC_BUILTIN and
        # LIBC_WASI options are what would give a mod file and clock imports.
        # Leaving them off is the sandbox -- a mod cannot call what was never
        # linked into its instance.
        set(WAMR_BUILD_INTERP           1)
        # The fast interpreter is roughly twice the speed of the classic one and
        # is what every shipped SDK is measured against. It has two structural
        # limits, both INT16_MAX, that the classic interpreter does not:
        #
        #   - a function's params + locals (wasm_loader.c, "fast interpreter
        #     offset overflow")
        #   - a function's operand stack depth (same error, different check)
        #
        # Ordinary mods are nowhere near either. A large C interpreter compiled
        # to wasm can be: CPython 3.12 trips the operand-stack limit and will
        # not load at all under the fast interpreter. Turning this OFF is the
        # only way to run one, at the cost of slowing every other mod, so it is
        # an explicit choice rather than a default.
        option(OD_MODS_FAST_INTERP
               "Use WAMR's fast interpreter (off = classic, slower but no INT16_MAX limits)" ON)
        if(OD_MODS_FAST_INTERP)
            set(WAMR_BUILD_FAST_INTERP  1)
        else()
            set(WAMR_BUILD_FAST_INTERP  0)
        endif()
        set(WAMR_BUILD_AOT              0)
        set(WAMR_BUILD_JIT              0)
        set(WAMR_BUILD_LIBC_BUILTIN     0)
        set(WAMR_BUILD_LIBC_WASI        0)
        set(WAMR_BUILD_LIB_PTHREAD      0)
        set(WAMR_BUILD_LIB_WASI_THREADS 0)
        set(WAMR_BUILD_MULTI_MODULE     0)
        set(WAMR_BUILD_SHARED_MEMORY    0)
        set(WAMR_BUILD_SIMD             0)

        # ── NO HARDWARE STACK GUARD ON THE BSDs ──
        #
        # WAMR guards the native stack with mprotected pages, and
        # init_stack_guard_pages() FAILS on FreeBSD -- every instantiation
        # then dies with "Failed to init stack guard pages" and the runtime
        # never comes up at all. Measured on FreeBSD 14.5/arm64: ModArchiveTest
        # passed 60/60 and ModRuntimeTest failed 11 of 68, all of them that
        # one message.
        #
        # This disables the check for the NATIVE STACK only. Memory bound
        # checks are untouched, so a mod still cannot read or write outside
        # its own linear memory -- what is lost is the hardware trap on a
        # runaway native recursion, which WAMR then handles in software.
        #
        # Nothing else would have found this: the mod tests had never run on a
        # BSD. CI builds mods for FreeBSD and runs none of them.
        od_contains_any(_od_sys_bsd "${CMAKE_SYSTEM_NAME}" BSD DragonFly)
        if(_od_sys_bsd)
            set(WAMR_DISABLE_STACK_HW_BOUND_CHECK 1)
        endif()
        # LLVM emits memory.copy/memory.fill by default, so a mod built with a
        # current clang needs this to link at all.
        set(WAMR_BUILD_BULK_MEMORY      1)
        # Gives us wasm_runtime_set_instruction_count_limit, which is how
        # limits.fuelPerTurn is enforced. Without it an infinite loop in a hook
        # would hang the turn.
        #
        # Necessary but NOT sufficient on MSVC: WAMR 2.4.5's fast interpreter
        # only checks the limit on its computed-goto dispatch path, which MSVC
        # does not compile. See the PATCH_COMMAND below -- without it this
        # option is accepted and does nothing on Windows.
        set(WAMR_BUILD_INSTRUCTION_METERING 1)

        # CMAKE_SYSTEM_PROCESSOR is the HOST. Wherever the target differs from
        # the host it is the wrong variable, and WAMR picks its architecture
        # -- including which invokeNative assembly trampoline to assemble --
        # from whatever it is told here. Two ways to get it wrong, both hit:
        #
        #   macOS    -DCMAKE_OSX_ARCHITECTURES=x86_64 on Apple Silicon (how the
        #            Intel build is qualified on an M1 under Rosetta) left this
        #            as arm64, so WAMR was configured "Build as target AARCH64"
        #            while clang emitted x86_64. Nothing failed at configure or
        #            link; the runtime was just built for the wrong machine.
        #
        #   Windows  -A x64 on an ARM64 Windows host (how the shipped build is
        #            qualified in a UTM guest) left this as ARM64, so WAMR chose
        #            invokeNative_aarch64.s -- GAS syntax, which MSVC's armasm64
        #            cannot assemble. That one DOES fail, twenty minutes in, as
        #            "unresolved external symbol invokeNative", which names
        #            neither the architecture nor the file.
        set(od_wamr_arch "${CMAKE_SYSTEM_PROCESSOR}")
        if(APPLE AND CMAKE_OSX_ARCHITECTURES)
            # May be a universal list ("arm64;x86_64"). WAMR takes one target and
            # a universal build of it is not something this project produces, so
            # the first entry is the one that decides.
            list(GET CMAKE_OSX_ARCHITECTURES 0 od_wamr_arch)
        elseif(MSVC AND CMAKE_CXX_COMPILER_ARCHITECTURE_ID)
            # The compiler's own target: x64, X86 or ARM64. Right under the
            # Visual Studio generator AND under Ninja with vcvars -- where there is
            # no -A, CMAKE_SYSTEM_PROCESSOR names the HOST (AMD64), and a 32-bit
            # build was told X86_64.
            set(od_wamr_arch "${CMAKE_CXX_COMPILER_ARCHITECTURE_ID}")
        elseif(CMAKE_GENERATOR_PLATFORM)
            # Visual Studio generators: -A x64 / -A ARM64 / -A Win32.
            set(od_wamr_arch "${CMAKE_GENERATOR_PLATFORM}")
        endif()

        # BY POINTER SIZE FIRST. CMAKE_SYSTEM_PROCESSOR follows `uname -m`, the
        # KERNEL: gcc -m32 on x86_64 says x86_64, and a 32-bit Arm userland on a
        # 64-bit kernel (Raspberry Pi OS) says aarch64 -- and each picked a
        # 64-bit invokeNative a 32-bit build cannot link. The same correction the
        # odseal block makes. Before it, 32-bit Arm matched nothing and became
        # X86_32, so WAMR assembled the x86 trampoline for an Arm compiler, and
        # riscv64 fell through to X86_64.
        #
        # x64 and Win32 are spellings only the Visual Studio generators use, so
        # they have to be matched here or -A x64 falls through to the default and
        # the whole exercise silently does nothing.
        string(SUBSTRING "${od_wamr_arch}" 0 3 _od_wamr_head)
        string(TOLOWER "${_od_wamr_head}" _od_wamr_head)
        od_starts_with_any(_od_wamr_aarch64 "${od_wamr_arch}" aarch64)
        od_contains_any(_od_wamr_arm64 "${od_wamr_arch}" arm64 aarch64 ARM64)
        od_starts_with_any(_od_wamr_riscv64 "${od_wamr_arch}" riscv64)
        od_contains_any(_od_wamr_x64 "${od_wamr_arch}" x86_64 AMD64 amd64 x64 X64)
        if(CMAKE_SIZEOF_VOID_P EQUAL 4)
            if(ANDROID AND (_od_wamr_head STREQUAL "arm" OR _od_wamr_aarch64))
                # armeabi-v7a is SOFTFP: floats travel in core registers, so the
                # VFP trampoline below would hand a mod the wrong float
                # arguments, silently. ARMV7 -> invokeNative_arm.s.
                set(WAMR_BUILD_TARGET "ARMV7")
            elseif(_od_wamr_head STREQUAL "arm" OR _od_wamr_aarch64)
                # armhf: hard-float VFP calling convention -> invokeNative_arm_vfp.s
                set(WAMR_BUILD_TARGET "ARMV7_VFP")
            else()
                set(WAMR_BUILD_TARGET "X86_32")
            endif()
        elseif(_od_wamr_arm64)
            set(WAMR_BUILD_TARGET "AARCH64")
        elseif(_od_wamr_riscv64)
            # lp64d: the double-float ABI every riscv64 Linux distribution uses.
            set(WAMR_BUILD_TARGET "RISCV64_LP64D")
        elseif(_od_wamr_x64)
            set(WAMR_BUILD_TARGET "X86_64")
        else()
            set(WAMR_BUILD_TARGET "X86_64")
        endif()
        message(STATUS "WAMR target architecture: ${WAMR_BUILD_TARGET} (from ${od_wamr_arch})")

        # THE ARM TRAMPOLINE NEEDS ITS FPU NAMED. invokeNative_arm_vfp.s loads
        # float arguments with vldr, and whether gcc tells the assembler there
        # is a VFP unit depends on how that gcc was configured: Debian 12's
        # arm-linux-gnueabihf-gcc 12 does, Ubuntu 22.04's gcc 11 (the CI cross
        # compiler) does not, and the build stopped at "selected processor does
        # not support `vldr s0,[r4,#0]' in ARM mode". vfpv3-d16 is the armhf ABI
        # baseline, which is what the C code is compiled for anyway.
        if(WAMR_BUILD_TARGET STREQUAL "ARMV7_VFP" AND NOT MSVC)
            add_compile_options($<$<COMPILE_LANGUAGE:ASM>:-mfpu=vfpv3-d16>)
        endif()

        # MSVC ON ARM64 GETS ITS OWN invokeNative. WAMR ships the trampoline the
        # interpreter calls host functions through as GAS syntax for AArch64
        # (invokeNative_aarch64.s) and as MASM only for x64 and ia32, and
        # armasm64 cannot read GAS -- so the symbol was never defined and the
        # link failed twenty minutes in. This configure used to stop here.
        #
        # src/mods/invokeNative_arm64_msvc.asm is the same routine translated to
        # armasm64 syntax (Windows on Arm64 uses AAPCS64 for ordinary calls). It
        # is assembled and added to vmlib below, once vmlib exists. WAMR still
        # lists its .s file, but under MSVC .s has no enabled language, so CMake
        # drops it and there is exactly one invokeNative.
        set(od_wamr_msvc_arm64 OFF)
        if(MSVC AND WAMR_BUILD_TARGET STREQUAL "AARCH64")
            set(od_wamr_msvc_arm64 ON)
            message(STATUS "WAMR: MSVC Arm64 -- invokeNative from "
                           "src/mods/invokeNative_arm64_msvc.asm (armasm64)")
        endif()

        # WAMR picks its platform layer the same way it picked its architecture:
        # from the host. Its CMakeLists does
        #     string(TOLOWER ${CMAKE_HOST_SYSTEM_NAME} WAMR_BUILD_PLATFORM)
        # which is right whenever host and target agree, and wrong in exactly
        # the case the mingw toolchain exists for. Cross-compiling to Windows
        # from this Mac built core/shared/platform/DARWIN against a Windows
        # sysroot and stopped at "poll.h: No such file or directory" -- a header
        # the target does not have, named by a file the target should never have
        # been compiling.
        #
        # CMAKE_SYSTEM_NAME is the target, and lowercased it already spells the
        # three directory names under core/shared/platform that this project
        # ships: Windows -> windows, Darwin -> darwin, Linux -> linux.
        if(NOT DEFINED WAMR_BUILD_PLATFORM)
            string(TOLOWER "${CMAKE_SYSTEM_NAME}" WAMR_BUILD_PLATFORM)
            message(STATUS "WAMR target platform: ${WAMR_BUILD_PLATFORM} "
                           "(from CMAKE_SYSTEM_NAME, not the host)")
        endif()

        # OpenBSD, NetBSD, DragonFly, MidnightBSD, illumos, Haiku and SerenityOS: the POSIX
        # layer in cmake/wamr-posix, since WAMR ships none for them. Software bounds checks there, as on a
        # mingw build: hardware checks need guard pages, a fault handler and the
        # thread's stack bounds, which WAMR only knows how to ask Linux and
        # macOS for. Slower, equally safe.
        od_contains_any(_od_wamr_posix "${CMAKE_SYSTEM_NAME}"
                        OpenBSD NetBSD DragonFly MidnightBSD SunOS Haiku SerenityOS)
        if(_od_wamr_posix AND NOT DEFINED SHARED_PLATFORM_CONFIG)
            set(SHARED_PLATFORM_CONFIG "${CMAKE_CURRENT_SOURCE_DIR}/cmake/wamr-posix/shared_platform.cmake")
            set(WAMR_DISABLE_HW_BOUND_CHECK 1)
            message(STATUS "WAMR: project POSIX platform layer for ${CMAKE_SYSTEM_NAME}, software bounds checks")
        endif()

        # WAMR traps out-of-bounds wasm memory access in hardware where it can:
        # guard pages, plus a handler to turn the fault into a wasm trap. On
        # Windows that handler is __try/__except -- Structured Exception
        # Handling, an MSVC extension. MSVC compiles it, which is why the
        # shipped Windows build is unaffected and keeps hardware checks.
        #
        # mingw's gcc has no __try, so a cross-build stops at
        #     wasm_runtime.c:3619: '__try' undeclared
        # after twenty minutes. The code is inside #ifdef OS_ENABLE_HW_BOUND_CHECK,
        # so turning that off is what makes the mod runtime buildable there at
        # all -- the alternative is a Windows build with no mod system, which is
        # what -DOD_ENABLE_MODS=OFF gives and is not the same product.
        #
        # What is given up is the mechanism, NOT the check: WAMR falls back to
        # bounds-checking every access in software. Slower, equally safe, and it
        # applies only to a mingw-cross build -- never to what CI ships.
        if(WIN32 AND NOT MSVC)
            set(WAMR_DISABLE_HW_BOUND_CHECK 1)
            message(STATUS "WAMR: software bounds checks (no __try on this "
                           "compiler); hardware checks need MSVC")
        endif()

        # WAMR contradicts itself about assemblers on mingw, and the result is a
        # link error rather than a build error.
        #
        # invokeNative is the assembly trampoline the interpreter calls host
        # functions through. WAMR picks the right SOURCE for mingw --
        # iwasm_common.cmake tests `if (NOT MINGW)` and chooses
        # invokeNative_mingw_x64.s, GAS syntax. But runtime_lib.cmake picks the
        # ASSEMBLER by platform alone:
        #     if (WAMR_BUILD_PLATFORM STREQUAL "windows") enable_language(ASM_MASM)
        # MASM claims .asm and not .s, so the file it deliberately selected has
        # no assembler, is quietly dropped, and the failure surfaces only at
        # link as "undefined reference to `invokeNative'" -- with no object file
        # anywhere to explain it.
        #
        # Enabling ASM alongside gives .s a compiler again. MSVC is untouched:
        # there MASM is correct, invokeNative_em64.asm is the file selected, and
        # this branch never runs.
        if(WIN32 AND NOT MSVC)
            enable_language(ASM)
        endif()

        # The patch restores the fuel limit in the fast interpreter on compilers
        # without computed goto -- MSVC, so Windows. Applied on every platform,
        # not just MSVC: the edit is a no-op for the branch gcc and clang
        # compile, and a source tree that differs per host is one nobody can
        # reproduce. cmake/wamr_fast_interp_metering.cmake explains the bug, and
        # fails the configure rather than applying quietly if WAMR moves.
        FetchContent_Declare(wamr
            GIT_REPOSITORY https://github.com/bytecodealliance/wasm-micro-runtime.git
            GIT_TAG WAMR-2.4.5
            GIT_SHALLOW TRUE
            EXCLUDE_FROM_ALL          # keep WAMR's install() rules out of ours
            PATCH_COMMAND ${CMAKE_COMMAND} -DWAMR_SRC=<SOURCE_DIR>
                          -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/wamr_fast_interp_metering.cmake
                  # Windows on Arm64 gets AAPCS64 argument packing, not the x64
                  # rules WAMR applies to every _WIN32. See the script.
                  COMMAND ${CMAKE_COMMAND} -DWAMR_SRC=<SOURCE_DIR>
                          -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/wamr_windows_arm64_abi.cmake
                  # NetBSD's libc declares popcount32/64; WAMR's statics clash.
                  COMMAND ${CMAKE_COMMAND} -DWAMR_SRC=<SOURCE_DIR>
                          -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/wamr_netbsd_popcount.cmake
        )
        FetchContent_MakeAvailable(wamr)

        # The MSVC Arm64 trampoline (see od_wamr_msvc_arm64 above). Assembled by
        # armasm64 directly, through a custom command rather than the ASM_MARMASM
        # language, which needs CMake 3.26 -- this project asks for 3.20. armasm64
        # sits beside cl.exe in every Arm64-targeting MSVC toolset.
        if(od_wamr_msvc_arm64 AND TARGET vmlib)
            get_filename_component(od_cl_dir "${CMAKE_CXX_COMPILER}" DIRECTORY)
            find_program(OD_ARMASM64 armasm64 HINTS "${od_cl_dir}" NO_DEFAULT_PATH)
            if(NOT OD_ARMASM64)
                find_program(OD_ARMASM64 armasm64)
            endif()
            if(NOT OD_ARMASM64)
                message(FATAL_ERROR
                    "MSVC Arm64 build of the mod runtime needs armasm64.exe, and it "
                    "is not beside ${CMAKE_CXX_COMPILER} or on PATH. Install the "
                    "\"MSVC ARM64 build tools\" component, or configure with "
                    "-DOD_ENABLE_MODS=OFF for a build without the mod system.")
            endif()
            set(od_inv_src "${CMAKE_CURRENT_SOURCE_DIR}/src/mods/invokeNative_arm64_msvc.asm")
            set(od_inv_obj "${CMAKE_CURRENT_BINARY_DIR}/invokeNative_arm64_msvc.obj")
            add_custom_command(
                OUTPUT  "${od_inv_obj}"
                COMMAND "${OD_ARMASM64}" -nologo -o "${od_inv_obj}" "${od_inv_src}"
                DEPENDS "${od_inv_src}"
                COMMENT "armasm64 invokeNative_arm64_msvc.asm"
                VERBATIM)
            set_source_files_properties("${od_inv_obj}" PROPERTIES
                EXTERNAL_OBJECT TRUE GENERATED TRUE)
            # A library of its own, in THIS directory. A custom command's output
            # only has a build rule for targets in the directory that declared
            # it, and vmlib lives in WAMR's -- adding the object to vmlib directly
            # would name a file nothing knows how to make. vmlib then carries it
            # on its interface, so everything that links the runtime links this.
            add_library(od_invokenative_arm64 STATIC "${od_inv_obj}")
            set_target_properties(od_invokenative_arm64 PROPERTIES LINKER_LANGUAGE C)
            # BUILD_INTERFACE because WAMR's own CMakeLists puts vmlib in an
            # install(EXPORT "iwasmTargets") set, and a plain interface link made
            # generation fail: "vmlib ... requires target od_invokenative_arm64
            # that is not in any export set". This project never installs WAMR;
            # the wrapper keeps the link for the build and out of the export.
            target_link_libraries(vmlib INTERFACE $<BUILD_INTERFACE:od_invokenative_arm64>)
            message(STATUS "WAMR: armasm64 = ${OD_ARMASM64}")
        endif()

        # WAMR's own CMakeLists ends vmlib's link line with
        #     target_link_libraries(vmlib PUBLIC ... -lm -ldl ...)
        # unconditionally, on every platform. -ldl is POSIX dynamic loading,
        # which Windows does not have and mingw's ld does not fake:
        #     cannot find -ldl: Invalid argument
        # and because it is PUBLIC it reaches this project's link line, not just
        # WAMR's own.
        #
        # MSVC IS NOT EXEMPT, though this block used to say it was. CMake hands
        # the flags to link.exe with the slash it expects, and the Windows CI
        # log has been carrying the result on every build:
        #     LINK : warning LNK4044: unrecognized option '/lm'; ignored
        #     LINK : warning LNK4044: unrecognized option '/ldl'; ignored
        # Ignored is not the same as absent: they are two warnings per link,
        # every link, in a log people are meant to read for real failures. MSVC
        # needs neither -- the maths functions are in the CRT and there is no
        # libdl to load -- so both come off there.
        #
        # mingw keeps -lm: it does provide a libm, if only a stub.
        #
        # Haiku likewise has no libdl, and no libm: dlopen and the maths
        # functions are both in libroot, which every program links anyway.
        #
        # OpenBSD and NetBSD have no libdl either (dlopen is in libc), and
        # their linkers say so:
        #     ld: error: unable to find library -ldl     (OpenBSD)
        #     ld: cannot find -ldl                        (NetBSD)
        # Both keep -lm, which they have.
        set(od_vmlib_no_libdl FALSE)
        if(WIN32 OR HAIKU OR CMAKE_SYSTEM_NAME STREQUAL "OpenBSD"
           OR CMAKE_SYSTEM_NAME STREQUAL "NetBSD")
            set(od_vmlib_no_libdl TRUE)
        endif()
        if(od_vmlib_no_libdl AND TARGET vmlib)
            foreach(prop LINK_LIBRARIES INTERFACE_LINK_LIBRARIES)
                get_target_property(od_vmlib_libs vmlib ${prop})
                if(od_vmlib_libs)
                    list(REMOVE_ITEM od_vmlib_libs "-ldl")
                    if(MSVC OR HAIKU)
                        list(REMOVE_ITEM od_vmlib_libs "-lm")
                    endif()
                    set_target_properties(vmlib PROPERTIES ${prop} "${od_vmlib_libs}")
                endif()
            endforeach()
            if(MSVC OR HAIKU)
                message(STATUS "WAMR: dropped -ldl and -lm from vmlib (both in the C library here)")
            else()
                message(STATUS "WAMR: dropped -ldl from vmlib (no libdl here)")
            endif()
        endif()

        # WAMR's Android layer logs through __android_log_vprint, which lives in
        # liblog. The game's own library links it already; odmod-check and the
        # mod tests did not, and failed to link. On vmlib, so every user gets it.
        if(ANDROID AND TARGET vmlib)
            target_link_libraries(vmlib INTERFACE log)
        endif()

        # WAMR's wasm_export.h declares its whole API __declspec(dllimport) on
        # MSVC unless COMPILING_WASM_RUNTIME_API is defined. We link vmlib
        # STATICALLY, so without this every call resolved to an __imp_ symbol
        # that no DLL provides -- 22 unresolved externals at link time, on a
        # Windows build where every source file had compiled cleanly.
        #
        # Set as INTERFACE on vmlib rather than on each consumer: six targets
        # link it, and a define that has to be repeated is a define somebody
        # forgets on the seventh.
        if(MSVC AND TARGET vmlib)
            target_compile_definitions(vmlib INTERFACE COMPILING_WASM_RUNTIME_API)
        endif()
        set(OD_MODS_BACKEND "wamr")
    endif()
endif()
message(STATUS "Gearbox mod runtime backend: ${OD_MODS_BACKEND}")

# --- Multiplayer transport ---
#
# Optional for the same reason the mod runtime is: the game must still build on
# a machine that cannot fetch mbedTLS. Without it, src/net/WsUnavailable.cpp is
# linked instead and the multiplayer menu says this build cannot connect --
# rather than the build failing outright.
#
# The web target needs nothing fetched: the browser already has a WebSocket and
# already has the certificate store, and would not permit a raw socket anyway.
# On for the PS Vita as well: odVitaNetInit (src/platform/Vita.cpp) loads and
# starts the network module, the kernel's generator stands in for mbedTLS's
# entropy sources, and the game ships its own root certificates (data/certs).
option(OD_ENABLE_NET "Build the multiplayer transport" ON)

# Which account service a build points at, baked in at compile time.
#
# EMPTY BY DEFAULT, and that is not an oversight -- see the note on
# Config::accountIssuer. A build made by somebody else must not guess at a host,
# because they may be running their own service and a hardcoded fallback would
# quietly send their players' logins to ours.
#
# What that left unanswered is how the OFFICIAL build carries the official one.
# It cannot come from data/config.json: that file is user data, deliberately
# absent from every zip and installer. So v1.0.4a shipped with sign-in disabled
# on all four platforms, telling players to add a key to a file they do not
# have. This is where the release sets it, and nothing else does.
#
# A value in config.json still overrides it, so a player can point at their own.
set(OD_ACCOUNT_ISSUER "" CACHE STRING
    "Account service URL baked into the build (empty = no sign-in offered)")
message(STATUS "Account service: ${OD_ACCOUNT_ISSUER}")

# The Discord application id for rich presence. Public -- it is in every
# presence payload -- and baked so a downloaded build has presence without the
# player creating an application of their own. Empty means no presence.
set(OD_DISCORD_APP_ID "" CACHE STRING
    "Discord application id baked into the build (empty = no rich presence)")
message(STATUS "Discord presence: ${OD_DISCORD_APP_ID}")

# The public keys achievement grants verify against: base64url raw Ed25519
# keys, comma-separated, newest first. NOT the session-token key -- see
# net/src/achievements/grant.ts for why the two have different lifetimes.
# Empty means achievements are still counted and claimed, but no grant can be
# verified, so the collection shows them as waiting. net/setup-achievement-key.sh
# prints the value to put here.
set(OD_ACHIEVEMENT_KEYS "" CACHE STRING
    "Achievement-grant public keys baked into the build (empty = cannot verify grants)")

# Into a generated header rather than a -D; see src/AccountIssuer.h.in for
# what went wrong when it was a define.
configure_file("${CMAKE_CURRENT_SOURCE_DIR}/src/AccountIssuer.h.in"
               "${CMAKE_CURRENT_BINARY_DIR}/generated/AccountIssuer.h" @ONLY)

set(OD_NET_BACKEND "none")
if(OD_ENABLE_NET)
    if(EMSCRIPTEN)
        set(OD_NET_BACKEND "browser")
        # The browser does TLS, so the web build needs none of mbedTLS's TLS --
        # but it does need its CRYPTO, to seal a long-form game's orders
        # (src/net/TurnSeal.cpp). Without it a browser could not host long-form
        # at all. The same library and the same TurnSeal.cpp as every other
        # build, rather than a WebCrypto twin: a second implementation of a
        # format is a second chance to disagree about it, and WebCrypto is
        # async, which this synchronous call site could only meet by unwinding.
        # Only mbedcrypto is linked; the linker drops what sealing does not use.
        include(FetchContent)
        set(ENABLE_PROGRAMS   OFF CACHE BOOL "" FORCE)
        set(ENABLE_TESTING    OFF CACHE BOOL "" FORCE)
        set(MBEDTLS_FATAL_WARNINGS OFF CACHE BOOL "" FORCE)
        FetchContent_Declare(mbedtls
            GIT_REPOSITORY https://github.com/Mbed-TLS/mbedtls.git
            GIT_TAG v3.6.7
            GIT_SHALLOW TRUE
            EXCLUDE_FROM_ALL
        )
        FetchContent_MakeAvailable(mbedtls)
    else()
        include(FetchContent)
        # TLS only. No programs, no tests, no self-test binaries: this is
        # linked into a game, and every extra target is build time nobody asked
        # for.
        set(ENABLE_PROGRAMS   OFF CACHE BOOL "" FORCE)
        set(ENABLE_TESTING    OFF CACHE BOOL "" FORCE)
        set(MBEDTLS_FATAL_WARNINGS OFF CACHE BOOL "" FORCE)
        FetchContent_Declare(mbedtls
            GIT_REPOSITORY https://github.com/Mbed-TLS/mbedtls.git
            GIT_TAG v3.6.7
            GIT_SHALLOW TRUE
            EXCLUDE_FROM_ALL
        )
        FetchContent_MakeAvailable(mbedtls)
        set(OD_NET_BACKEND "mbedtls")
        # THE PS VITA. mbedTLS's socket, timing and platform code #error on
        # anything that is not Unix or Windows; VitaSDK's newlib has the BSD
        # socket and clock calls they use, so they are told it is Unix. Its
        # entropy sources (/dev/urandom, getrandom) do not exist there, so they
        # are off and mbedtls_hardware_poll, on the kernel's generator, is the
        # source instead. PUBLIC so the game compiles against the same config.
        # mbedTLS 3 also wants a millisecond clock (mbedtls_ms_time) and finds
        # it only on Windows or where _POSIX_VERSION is set, which newlib on
        # the Vita does not set: "#error No mbedtls_ms_time available". So the
        # build supplies it too (MBEDTLS_PLATFORM_MS_TIME_ALT, in Vita.cpp).
        if(VITA)
            foreach(_od_mbed mbedcrypto mbedx509 mbedtls)
                if(TARGET ${_od_mbed})
                    target_compile_definitions(${_od_mbed} PRIVATE __unix__=1)
                endif()
            endforeach()
            target_compile_definitions(mbedcrypto PUBLIC
                MBEDTLS_NO_PLATFORM_ENTROPY MBEDTLS_ENTROPY_HARDWARE_ALT
                MBEDTLS_PLATFORM_MS_TIME_ALT)
        endif()
    endif()
endif()
message(STATUS "Multiplayer transport backend: ${OD_NET_BACKEND}")

# --- Peer-to-peer fallback -----------------------------------------------
#
# For the player who cannot reach a host directly: WebRTC data channels over
# ICE, with the offer/answer exchange going through the account service as
# matchmaking (see NetSignal in src/net/NetProtocol.h). The media path is peer
# to peer, so this is not a relay.
#
# OFF by default, and deliberately so. libdatachannel pulls in usrsctp, libjuice
# and plog, which is a large addition to a build that currently fetches two
# things -- and the direct path works without it. A build with this off says
# plainly that the fallback is unavailable rather than failing to compile, which
# is the same bargain the mod runtime and the transport already make.
#
# USE_MBEDTLS matters: without it libdatachannel wants OpenSSL, and this project
# links mbedTLS precisely so that it builds on a machine with nothing installed.
option(OD_ENABLE_P2P "Build the WebRTC peer-to-peer fallback (fetches libdatachannel)" OFF)

set(OD_P2P_BACKEND "none")
if(OD_ENABLE_P2P AND OD_ENABLE_NET AND NOT EMSCRIPTEN)
    include(FetchContent)
    # Ahead of libdatachannel's own modules, so its find_package(MbedTLS) picks
    # up the mbedTLS we already build rather than looking for an installed one.
    list(PREPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
    set(USE_MBEDTLS   ON  CACHE BOOL "" FORCE)   # reuse the TLS we already have
    set(NO_MEDIA      ON  CACHE BOOL "" FORCE)   # data channels only
    set(NO_WEBSOCKET  ON  CACHE BOOL "" FORCE)   # we have our own, in src/net
    set(NO_EXAMPLES   ON  CACHE BOOL "" FORCE)
    set(NO_TESTS      ON  CACHE BOOL "" FORCE)
    FetchContent_Declare(libdatachannel
        GIT_REPOSITORY https://github.com/paullouisageneau/libdatachannel.git
        GIT_TAG v0.24.5
        GIT_SHALLOW TRUE
        EXCLUDE_FROM_ALL
    )
    # libdatachannel exports install targets that reference mbedTLS, which is
    # not in any export set because we build it from source rather than
    # installing it. Nothing here is installed -- the game is packaged as an
    # app bundle -- so the rules are skipped for this subtree rather than
    # contorting mbedTLS into an export it has no other use for.
    # libdatachannel's mbedTLS backend references DTLS-SRTP unconditionally,
    # even with NO_MEDIA -- the block is behind `#elif USE_MBEDTLS` rather than
    # behind the media guard. mbedTLS ships that option off, so it is turned on
    # here. It is media-key negotiation we never use; enabling it is cheaper
    # than patching a dependency, and PUBLIC so libdatachannel compiles against
    # exactly the configuration mbedTLS was built with. A mismatch there is the
    # kind of thing that links fine and then misbehaves at runtime.
    if(TARGET mbedcrypto)
        target_compile_definitions(mbedcrypto PUBLIC MBEDTLS_SSL_DTLS_SRTP)
    endif()

    set(_od_skip_install "${CMAKE_SKIP_INSTALL_RULES}")
    set(CMAKE_SKIP_INSTALL_RULES ON)
    FetchContent_MakeAvailable(libdatachannel)
    set(CMAKE_SKIP_INSTALL_RULES "${_od_skip_install}")
    set(OD_P2P_BACKEND "libdatachannel")
endif()

# Both halves of the game need to know whether the fallback exists: the code
# that offers it, and PeerLink itself picking a backend.
if(OD_P2P_BACKEND STREQUAL "libdatachannel")
    set(OD_P2P_DEFS OD_ENABLE_P2P=1)
    set(OD_P2P_LIBS datachannel-static)
else()
    set(OD_P2P_DEFS "")
    set(OD_P2P_LIBS "")
endif()
# --- Greater Diplomacy translation layer (GDTL) ---
#
# open-dragoman converts a world between this game's .odmap and Greater
# Diplomacy 5's map directories. It is a separate MIT project with no code from
# either game in it, fetched at a tag so a build is reproducible.
#
# ON BY DEFAULT. The translation layer is now compiled into every build so the
# Experimental-tab toggle actually works wherever the game ships, instead of
# reporting "this build has no translation layer". The runtime option in the
# Experimental tab is STILL off until a player turns it on -- compiling it in
# only makes the feature available, it does not enable it for anyone.
#
# The cost this accepts: every configure now fetches open-dragoman, and because
# OD_DRAGOMAN_REF defaults to `main` a build tracks that branch rather than a
# fixed tag. Pin it for a build that must not move -- a release or a bisect:
#     cmake -B build -DOD_DRAGOMAN_REF=v0.3.1
# Turn the whole layer off (no fetch, toggle reports unavailable) with
# -DOD_ENABLE_GDTL=OFF.
option(OD_ENABLE_GDTL "Build the Greater Diplomacy 5 translation layer (fetches open-dragoman)" ON)

set(OD_GDTL_BACKEND "none")
if(OD_ENABLE_GDTL)
    include(FetchContent)
    set(DRAGOMAN_BUILD_TESTS  OFF CACHE BOOL "" FORCE)
    set(DRAGOMAN_BUILD_CLI    OFF CACHE BOOL "" FORCE)
    # Static only. The game is packaged as a bundle or a single executable and
    # has nowhere to put a second shared object next to it.
    set(DRAGOMAN_BUILD_SHARED OFF CACHE BOOL "" FORCE)
    # Which open-dragoman to build against. `main` by default, so a fix there
    # reaches this game without anyone remembering to bump a number here --
    # which is the failure this replaces: the pin sat at v0.3.0 while 0.3.1
    # fixed a bug that stopped every Python caller converting ten of Greater
    # Diplomacy 5's twelve shipped maps.
    #
    # The cost is real and worth stating: a build is then only reproducible
    # against whatever that branch was on the day. What makes it tolerable is
    # that this game's CI builds the translation layer on five platforms on
    # every push, so a regression upstream surfaces here within a run rather
    # than in somebody's release.
    #
    # Set it for a build that must not move -- a release, a bisect, an
    # investigation:
    #
    #     cmake -B build -DOD_ENABLE_GDTL=ON -DOD_DRAGOMAN_REF=v0.3.1
    set(OD_DRAGOMAN_REF "main" CACHE STRING
        "open-dragoman git ref to build against (a tag pins it; main tracks it)")
    message(STATUS "Greater Diplomacy translation: open-dragoman @ ${OD_DRAGOMAN_REF}")

    FetchContent_Declare(dragoman
        GIT_REPOSITORY https://github.com/Pr1nted/dragoman.git
        GIT_TAG ${OD_DRAGOMAN_REF}
        GIT_SHALLOW TRUE
        EXCLUDE_FROM_ALL
    )
    set(_od_skip_install "${CMAKE_SKIP_INSTALL_RULES}")
    set(CMAKE_SKIP_INSTALL_RULES ON)
    FetchContent_MakeAvailable(dragoman)
    set(CMAKE_SKIP_INSTALL_RULES "${_od_skip_install}")
    set(OD_GDTL_BACKEND "dragoman")
endif()

if(OD_GDTL_BACKEND STREQUAL "dragoman")
    set(OD_GDTL_DEFS OD_ENABLE_GDTL=1)
    set(OD_GDTL_LIBS dragoman)
else()
    set(OD_GDTL_DEFS "")
    set(OD_GDTL_LIBS "")
endif()
message(STATUS "Greater Diplomacy translation: ${OD_GDTL_BACKEND}")

# --- Mygrant: OD/GD5 multiplayer compatibility layer (ODMCL) ---
#
# A bridge that lets an OD client connect to a GD5 multiplayer server and
# vice versa, translating orders, province state and protocol framing.
# The translation core is specified in MicroFahr (.mfahr) with C++ I/O.
# Skipped on Emscripten (no raw sockets).
option(OD_ENABLE_ODMCL "Build the OD/GD5 multiplayer compatibility layer (mygrant)" ON)

set(OD_ODMCL_LIBS "")
set(OD_ODMCL_DEFS "")
# Cross-play is multiplayer: without the transport there is nothing for it to
# carry, and Mygrant would still pull in mbedTLS, which DOS, RISC OS, the Wii
# and the Vita cannot build.
if(OD_ENABLE_ODMCL AND OD_ENABLE_NET AND NOT EMSCRIPTEN)
    set(MYGRANT_BUILD_CLI   OFF CACHE BOOL "" FORCE)
    set(MYGRANT_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    # Mygrant lives in its own repository (github.com/Pr1nted/mygrant). A checkout beside this one wins, so local work on the bridge
    # needs no push; otherwise a pinned tag is fetched:
    #     cmake -B build -DOD_MYGRANT_REF=v0.2.0
    #     cmake -B build -DOD_MYGRANT_DIR=/path/to/mygrant
    set(OD_MYGRANT_REF "v0.2.6" CACHE STRING "mygrant git tag to build against")
    set(OD_MYGRANT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../mygrant" CACHE PATH "mygrant checkout; used when it exists")
    if(EXISTS "${OD_MYGRANT_DIR}/CMakeLists.txt")
        add_subdirectory("${OD_MYGRANT_DIR}" mygrant-build)
        message(STATUS "  mygrant from ${OD_MYGRANT_DIR}")
    else()
        include(FetchContent)
        FetchContent_Declare(mygrant
            GIT_REPOSITORY https://github.com/Pr1nted/mygrant.git
            GIT_TAG        ${OD_MYGRANT_REF})
        FetchContent_MakeAvailable(mygrant)
        message(STATUS "  mygrant fetched at ${OD_MYGRANT_REF}")
    endif()
    set(OD_ODMCL_LIBS mygrant_bridge)
    set(OD_ODMCL_DEFS OD_ENABLE_ODMCL=1)
    message(STATUS "Multiplayer compatibility layer: mygrant (ODMCL)")
else()
    message(STATUS "Multiplayer compatibility layer: disabled")
endif()

message(STATUS "Peer-to-peer fallback: ${OD_P2P_BACKEND}")

# --- libdeflate: deflate, inflate and CRC-32 for saves ---
#
# miniz still reads and writes the zip structure; libdeflate does the
# compression of what goes in it. On a late-game state.json it compresses at
# level 6 in a third of miniz's time and 3% smaller, inflates 3.4x faster, and
# its CRC-32 uses the CPU's instructions rather than a table -- every zip entry
# is checksummed on write and on read. The output is ordinary deflate, so every
# older build reads what this one writes. Linked at the bottom of this file into
# every target that compiles SaveManager.cpp.
FetchContent_Declare(libdeflate
    URL https://github.com/ebiggers/libdeflate/archive/refs/tags/v1.24.tar.gz
    URL_HASH SHA256=ad8d3723d0065c4723ab738be9723f2ff1cb0f1571e8bfcf0301ff9661f475e8
    EXCLUDE_FROM_ALL
)
set(LIBDEFLATE_BUILD_SHARED_LIB OFF CACHE BOOL "" FORCE)
set(LIBDEFLATE_BUILD_GZIP OFF CACHE BOOL "" FORCE)
set(_od_skip_install "${CMAKE_SKIP_INSTALL_RULES}")
set(CMAKE_SKIP_INSTALL_RULES ON)
FetchContent_MakeAvailable(libdeflate)
set(CMAKE_SKIP_INSTALL_RULES "${_od_skip_install}")

# libdeflate's x86 and Arm SIMD paths are chosen at compile time from the
# compiler's architecture macros, and need target attributes and alignments
# that not every toolchain this game targets has: DJGPP's COFF caps alignment
# at 16 (the AVX-512 tables want 64), SerenityOS's GCC knows no 'evex512',
# and the console and RISC OS toolchains are old ARM GCCs. There, build the
# portable C paths only: the same bytes out, slower, and nothing to miscompile.
# UEFI too: firmware enables no AVX state, so the wide paths would fault.
if(DJGPP OR VITA OR NINTENDO_3DS OR NINTENDO_WII OR OD_RISCOS OR OD_UEFI_TARGET
   OR CMAKE_SYSTEM_NAME STREQUAL "SerenityOS")
    set(_od_ld_defs "${libdeflate_SOURCE_DIR}/common_defs.h")
    file(READ "${_od_ld_defs}" _od_ld)
    string(FIND "${_od_ld}" "OD_LIBDEFLATE_PORTABLE" _od_ld_patched)
    if(_od_ld_patched EQUAL -1)
        string(FIND "${_od_ld}" "#undef ARCH_RISCV\n#ifdef _MSC_VER" _od_ld_at)
        if(_od_ld_at EQUAL -1)
            message(FATAL_ERROR "libdeflate: common_defs.h changed; the portable-build patch no longer applies")
        endif()
        string(REPLACE "#undef ARCH_RISCV\n#ifdef _MSC_VER"
                       "#undef ARCH_RISCV\n#if defined(OD_LIBDEFLATE_PORTABLE)\n   /* no architecture-specific code (see the game's CMakeLists.txt) */\n#elif defined(_MSC_VER)"
                       _od_ld "${_od_ld}")
        file(WRITE "${_od_ld_defs}" "${_od_ld}")
    endif()
    target_compile_definitions(libdeflate_static PRIVATE OD_LIBDEFLATE_PORTABLE=1)
    message(STATUS "libdeflate: portable C paths only (no x86/Arm SIMD) on this toolchain")
endif()

# --- Game target ---
# EVERY TARGET BUILT FROM THIS LIST MUST LINK `odseal`.
#
# src/Game.cpp and src/i18n/ include "odseal.h", and the header only reaches a
# compiler through the odseal target's include directories -- PUBLIC in the
# source branch, INTERFACE on the imported archive (see the odseal block
# above). Adding the include to a GAME_SOURCES file therefore silently breaks
# every target that was not linking it: the game and the server were fine,
# OpenDoctrinesServerUI, OrderValidationTest and PolicyRulesTest were not, and
# `tests/run_all.sh` failed at "fatal error: 'odseal.h' file not found" with
# nothing to say which target list had gone stale.
#
# The consumers are the six `${GAME_SOURCES}` references below; if you add a
# seventh, link odseal with it.
set(GAME_SOURCES
    main.cpp
    src/Game.cpp
    src/DateSystems.cpp
    src/DevLink.cpp
    # One seat played from outside a turn at a time: the FIFO agent door and
    # the browser build both go through it. See its header comment.
    src/Game_Agent.cpp
    # Built everywhere, a no-op off Windows. It is separate from Game.cpp
    # because Game.cpp must include <windows.h> with NOUSER -- which removes
    # MessageBoxA, the one call a fatal startup error needs. See its header.
    src/WinFatalDialog.cpp
    src/GameUpdates.cpp
    # curl as a child process, shared by the updater and the tunnel helper so
    # the two cannot drift back into having different answers. See its header.
    src/util/RunCurl.cpp
    # Built on every platform even though only the web build has the menu
    # entries: the archive half is ordinary std::filesystem and miniz, and a
    # file that compiles only under Emscripten is a file that breaks without
    # anyone noticing until a web build is attempted.
    src/OdState.cpp
    # Achievements: counted here, signed by the account service, verified
    # against keys baked below. See src/achievements/Achievements.h.
    src/achievements/Achievements.cpp
    src/achievements/GrantVerify.cpp
    # Steam, loaded at runtime if the depot shipped steam_api. Links nothing.
    src/platform/SteamBridge.cpp
    src/Game_Account.cpp
    src/Game_Achievements.cpp
    src/Game_Browsers.cpp
    # Built on every platform. Without OD_ENABLE_GDTL it compiles to stubs that
    # report the feature as unavailable, so the call sites in the browsers do
    # not have to be conditional. See its header.
    src/Game_Gdtl.cpp
    # The system file chooser. Was private to Game_Browsers.cpp and macOS-only.
    src/util/NativeDialog.cpp
    src/Game_Claims.cpp
    src/Game_Economy.cpp
    src/Game_Goods.cpp
    src/GoodsIcons.cpp
    src/Game_Loading.cpp
    src/Game_MapEditor.cpp
    src/Game_Menus.cpp
    src/Game_Weather.cpp
    src/MenuWeather.cpp
    src/Game_Mods.cpp
    src/Game_Multiplayer.cpp
    $<$<BOOL:${OD_ODMCL_DEFS}>:src/Game_CrossPlay.cpp>
    $<$<BOOL:${OD_ODMCL_DEFS}>:src/ui/CrossPlayPanel.cpp>
    src/Game_Policies.cpp
    src/Game_Parties.cpp
    src/Game_Assimilation.cpp
    src/Game_Exile.cpp
    src/Game_Population.cpp
    src/Game_PopulationUI.cpp
    src/Game_News.cpp
    src/Game_BattleReplay.cpp
    src/Game_WarMap.cpp
    src/Game_Campaign.cpp
    src/Game_Docs.cpp
    src/Game_Nationalisation.cpp
    # Monuments: the game half. The rules are src/Monuments.cpp, which has no
    # world in it and is linked by its own test as well as here.
    src/Game_Monuments.cpp
    src/Game_MonumentPanel.cpp
    # The military budget and the Army panel. Rules: src/MilitaryBudget.h.
    src/Game_Military.cpp
    src/Game_ArmyPanel.cpp
    src/Game_AirPanel.cpp
    src/menu/MenuModel.cpp
    src/menu/MenuJson.cpp
    src/menu/MenuLayout.cpp
    src/menu/MenuThemes.cpp
    src/menu/MenuRuntime.cpp
    src/Game_MenuTheme.cpp
    src/Game_Splash.cpp
    src/Game_Sheet.cpp
    src/Game_SheetArmy.cpp
    src/Game_SheetGround.cpp
    src/Game_SheetPolitics.cpp
    src/Game_SheetProfile.cpp
    src/Game_SheetMenus.cpp
    src/Game_SheetProvince.cpp
    src/Game_SheetTerritory.cpp
    src/Game_SheetResearch.cpp
    src/Game_MenuDrawer.cpp
    src/Game_MenuEditor.cpp
    src/Game_AirMissions.cpp
    src/Monuments.cpp
    src/Nationalisation.cpp
    src/WorldProvenance.cpp
    src/CountryFields.cpp
    src/ScriptCommands.cpp
    src/ModRenderLayer.cpp
    src/ModEffectLayer.cpp
    src/ModContent.cpp
    src/Parties.cpp
    src/Feedback.cpp
    src/util/OsVersion.cpp
    src/util/DesktopEntry.cpp
    src/Game_Feedback.cpp
    src/Game_Mail.cpp
    src/StreamSafe.cpp
    src/stream/ChatVote.cpp
    src/stream/IrcParse.cpp
    src/stream/ChatReader.cpp
    src/stream/OverlayFeed.cpp
    src/stream/JoinLink.cpp
    src/stream/Presence.cpp
    src/stream/DiscordRpc.cpp
    src/Game_ChatPlays.cpp
    src/Game_Announcements.cpp
    src/Game_Lfg.cpp
    src/Game_ModDir.cpp
    src/Game_AdminAnnounce.cpp
    src/Game_Llm.cpp
    # Threads on desktop, an ASYNCIFY queue in the browser. See its header.
    src/util/Async.cpp
    src/util/SoftwareGlRelaunch.cpp
    # Hand-run: --llm-letter, a real letter through the real send path.
    src/Game_LlmLetter.cpp
    src/Game_Moderation.cpp
    src/Game_DevReports.cpp
    src/Mail.cpp
    src/llm/Advisor.cpp
    src/llm/Runner.cpp
    src/net/ToolRelease.cpp
    src/Game_Render.cpp
    src/Game_Research.cpp
    src/Game_TurnLogic.cpp
    src/Fog.cpp
    src/Game_Fog.cpp
    src/Events.cpp
    src/Game_Spy.cpp
    src/Game_FogNet.cpp
    # What a remote player decides about their country, and the diplomacy
    # they are asked to answer. See its header comment.
    src/Game_MpChoices.cpp
    src/Game_AITrain.cpp
    src/Game_Screenshots.cpp
    src/Game_OjhFps.cpp
    src/Game_TutorialWalk.cpp
    src/Game_Language.cpp
    src/i18n/Locale.cpp
    src/i18n/Normalize.cpp
    src/i18n/Text.cpp
    src/i18n/Arabic.cpp
    src/i18n/ArabicShape.cpp
    src/i18n/Devanagari.cpp
    src/Game_Update.cpp
    src/Game_UI.cpp
    src/MapEditor.cpp
    src/MapEditorGen.cpp
    src/MapEditorBlocks.cpp
    src/ProceduralGenerator.cpp
    src/ScriptEngine.cpp
    src/ScriptEngine_Campaign.cpp
    src/script/Expr.cpp
    src/script/Dialects.cpp
    src/script/Blocks.cpp
    src/script/ScriptValue.cpp
    src/Audio.cpp
    src/Config.cpp
    src/Gamepad.cpp
    src/Touch.cpp
    src/TouchKeyboard.cpp
    src/OdFile.cpp
    src/UiScale.cpp
    src/Palette.cpp
    src/SaveManager.cpp
    src/GifEncoder.cpp
    src/Game_History.cpp
    src/Game_Comms.cpp
    src/comms/Transmission.cpp
    src/dialog/DialogScript.cpp
    src/dialog/DialogBox.cpp
    src/ai/NeuralNet.cpp
    src/ai/AISystem.cpp
    src/ai/AirBrain.cpp
    src/ai/ExileBrain.cpp
    # The AIPlayer seam's trace sink (OD_AI_TRACE) and the one Order type.
    # See docs/ai/REWORK_PLAN.md, groundwork items 1, 2 and 6.
    src/ai/AITrace.cpp
    src/sim/Order.cpp
    src/sim/OrderApply.cpp
    src/ai/ModelBlob.cpp
    src/map/LandSeaMap.cpp
    src/map/ProvinceMap.cpp
    src/map/ReducedMap.cpp
    src/map/BorderDistance.cpp
    src/map/RasterScale.cpp
    src/util/PngRows.cpp
    src/map/CountryMap.cpp
    src/renderer/MapRenderer.cpp
    src/renderer/EffectPass.cpp
    src/renderer/GlobeView.cpp
    src/map/SkyFile.cpp
    src/map/HistoryFile.cpp
    src/renderer/FlagRenderer.cpp
    src/flag/FlagGen.cpp
    src/flag/FlagLookalike.cpp
    src/renderer/NanoSVGWrapper.cpp
    src/mods/ModPackage.cpp
    src/net/ModAttest.cpp
    src/net/NetProtocol.cpp
    src/net/AccountClient.cpp
    src/net/BadgeStyle.cpp
    src/net/Host.cpp
    src/net/Announcements.cpp
    src/net/Lfg.cpp
    src/net/HostAddress.cpp
    src/net/ModDir.cpp
    src/net/HttpClient.cpp
    src/net/JoinTicket.cpp
    src/net/Lobby.cpp
    src/net/NetUrl.cpp
    src/net/RelayLink.cpp
    src/net/PeerLinkNative.cpp
    src/net/PeerLinkWeb.cpp
    src/net/PeerLinkUnavailable.cpp
    src/net/ServerBook.cpp
    src/net/Session.cpp
    src/net/NetZip.cpp
    src/net/TlsSocket.cpp
    src/net/Socks5.cpp
    src/net/TorClient.cpp
    src/net/TurnRunner.cpp
    src/net/TurnClock.cpp
    src/net/LobbyMap.cpp
    src/net/Tunnel.cpp
    src/net/TunnelInstall.cpp
    src/net/HostBook.cpp
    src/net/TurnSeal.cpp
    src/net/TurnStore.cpp
    src/net/TurnStoreRunner.cpp
    src/util/Ed25519.cpp
    src/util/PngWrite.cpp
    src/util/FileDialog.cpp
    src/PoliticalIdentity.cpp
    src/util/WebAssets.cpp
    src/util/WebPersist.cpp
    # Opening a page outside the game. Not raylib's OpenURL directly: in a
    # Discord Activity that call is refused silently. See its header.
    src/util/OpenLink.cpp
    src/Usage.cpp
    src/net/WorldSync.cpp
    src/net/WsCommon.cpp
    src/net/WsHandshake.cpp
    src/net/WsServer.cpp
    src/net/WsNative.cpp
    src/net/WsWeb.cpp
    src/net/WsUnavailable.cpp
    src/mods/ModRuntime.cpp
    src/mods/ModHost.cpp
    src/mods/ModProtected.cpp
    src/mods/ModManager.cpp
    src/mods/ModUpdates.cpp
    tools/map_generator/miniz.c
    tools/map_generator/miniz_tdef.c
    tools/map_generator/miniz_tinfl.c
    tools/map_generator/miniz_zip.c
)

# The NN inner loops (matvec + Adam) dominate AI training time; fast-math lets
# the compiler vectorize the sqrt/fma chains. Scoped to this file only so game
# logic keeps strict IEEE behavior. The forward kernels (denseLayer, dotLanes)
# switch reassociation back off for themselves: they vectorise by explicit
# lanes, and a fixed order is what keeps the split pass equal to the full one.
if(MSVC)
    # Same intent, MSVC's spelling. The GCC/Clang flags were being passed to cl
    # verbatim, which answered "command line warning D9002: ignoring unknown
    # option '-O3'" -- so on Windows this file was getting none of the
    # optimisation the comment above promises, silently.
    set_source_files_properties(src/ai/NeuralNet.cpp PROPERTIES COMPILE_OPTIONS "/O2;/fp:fast")
else()
    set_source_files_properties(src/ai/NeuralNet.cpp PROPERTIES COMPILE_OPTIONS "-O3;-ffast-math")
endif()

# WebAssembly SIMD for the border distance field, the one hand-vectorised loop
# (NEON and SSE2 are baseline on their targets and need no flag). OFF because
# a module holding even one SIMD instruction fails to load at all on an engine
# without it -- Safari before 16.4 -- and the scalar path writes the same bytes,
# so turning it on buys speed and nothing else. Scoped to that file: -msimd128
# on NeuralNet.cpp would let -ffast-math re-vectorise the nets and move every
# web decision. tests/border_distance_test.cpp passes under node either way.
option(OD_WEB_SIMD "Web build: WebAssembly SIMD for the border distance field" OFF)
if(EMSCRIPTEN AND OD_WEB_SIMD)
    set_source_files_properties(src/map/BorderDistance.cpp PROPERTIES COMPILE_OPTIONS "-msimd128")
endif()

# Map generation runs flood-fills and per-pixel passes over millions of pixels
# every time the map editor (or AI training) builds a world. At -O0 -- a Debug
# build -- that is tens of seconds of frozen UI per generation. Optimise the two
# self-contained compute kernels even in Debug, the same treatment NeuralNet.cpp
# gets above: ProceduralGenerator.cpp, and MapEditorGen.cpp (generateMap plus the
# per-pixel province/political passes, split out of MapEditor.cpp so the rest of
# the editor stays easy to step-debug). No fast-math: the noise stays strict
# IEEE so a seed reproduces.
if(MSVC)
    set_source_files_properties(src/ProceduralGenerator.cpp src/MapEditorGen.cpp PROPERTIES COMPILE_OPTIONS "/O2")
else()
    set_source_files_properties(src/ProceduralGenerator.cpp src/MapEditorGen.cpp PROPERTIES COMPILE_OPTIONS "-O2")
endif()

# ── Android: a shared library, not an executable ──
#
# An APK has no process to exec. NativeActivity dlopen()s a .so named in the
# manifest and calls into it, and raylib's PLATFORM_ANDROID backend supplies the
# android_main glue that then calls this game's own main(). So the only thing
# that changes here is the artifact kind; every source file is the same.
#
# raylib itself must be built as PLATFORM_ANDROID (pass -DPLATFORM=Android at
# configure time); with that set it pulls in native_app_glue and the EGL/GLESv2
# path instead of GLFW, which is verified by the linked binary carrying zero
# glfw symbols.
if(ANDROID)
    add_library(OpenDoctrines SHARED ${GAME_SOURCES})
    # The name the manifest's android.app.lib_name refers to.
    set_target_properties(OpenDoctrines PROPERTIES OUTPUT_NAME "opendoctrines")
    # Plain signature: the rest of this file links this target that way.
    target_link_libraries(OpenDoctrines log android EGL GLESv2 OpenSLES)
    # NativeActivity dlsym()s ANativeActivity_onCreate to start the app, and
    # that symbol lives in the NDK's native_app_glue -- which ships as SOURCE,
    # not as a prebuilt library, so it has to be compiled in. Without it the .so
    # links and exports android_main and the app still will not start.
    target_sources(OpenDoctrines PRIVATE
        ${CMAKE_ANDROID_NDK}/sources/android/native_app_glue/android_native_app_glue.c)
    target_include_directories(OpenDoctrines PRIVATE
        ${CMAKE_ANDROID_NDK}/sources/android/native_app_glue)
    # The glue's entry point is reached only by dlsym, so the linker must be
    # told to keep it rather than strip it as unreferenced.
    target_link_options(OpenDoctrines PRIVATE -u ANativeActivity_onCreate)
else()
add_executable(OpenDoctrines ${GAME_SOURCES})

# --- the live modding input shim, off by default -------------------------
#
# Force-included into every C++ translation unit of the game rather than
# included by hand, because the point is that no source file has to know. CXX
# only: the C sources in this target would not survive a header full of
# namespaces. See src/DevInput.h for what it does and why it is macros.
option(OD_DEV_INPUT "Let an external editor drive the game's input (development only)" OFF)
if(OD_DEV_INPUT)
    target_compile_options(OpenDoctrines PRIVATE
        $<$<COMPILE_LANGUAGE:CXX>:-include${CMAKE_CURRENT_SOURCE_DIR}/src/DevInput.h>)
    target_compile_definitions(OpenDoctrines PRIVATE OD_DEV_INPUT=1)
endif()

# --- high contrast, for every screen at once -----------------------------
#
# Force-included like the shims below, and for the same reason: about 3,500
# colours are written out where each screen draws them, and Theme.h decides
# every one of them in one place by shadowing raylib's drawing calls. It is an
# identity until a player turns High Contrast on. See src/Theme.h.
target_compile_options(OpenDoctrines PRIVATE
    $<$<COMPILE_LANGUAGE:CXX>:-include${CMAKE_CURRENT_SOURCE_DIR}/src/Theme.h>)

# --- the on-screen keyboard, for platforms that have no other one ---------
#
# Same mechanism, same reason: the game asks for typed characters in seventy
# places and none of them should have to know where the character came from.
# See src/TouchInput.h and src/TouchKeyboard.h.
#
# ON for Android, which has no keyboard this game can reach -- which is why
# every text field there, including the one an invite code goes in, could not
# be used at all. Available elsewhere so it can be looked at and photographed
# on a machine with a big screen; it still draws nothing unless
# OD_TOUCH_KEYBOARD is set in the environment.
option(OD_TOUCH_KEYBOARD "Draw an on-screen keyboard for text fields" OFF)
# Web too: the itch.io embed runs on phones, where there is no physical keyboard
# and the browser will not raise its own over a WebGL canvas. The shim is still
# cheap there -- osk::enabled() decides at runtime (a coarse pointer is a touch
# device), so a desktop browser falls straight through to raylib.
if(PLATFORM STREQUAL "Android" OR PLATFORM STREQUAL "Web" OR OD_TOUCH_KEYBOARD)
    target_compile_options(OpenDoctrines PRIVATE
        $<$<COMPILE_LANGUAGE:CXX>:-include${CMAKE_CURRENT_SOURCE_DIR}/src/TouchInput.h>)
    target_compile_definitions(OpenDoctrines PRIVATE OD_TOUCH_KEYBOARD=1)
endif()

# Let the linker drop code nothing reaches.
#
# The game links WAMR, mbedtls, HarfBuzz and raylib and uses a fraction of each,
# and nothing was asking ld to notice. Measured: the stripped binary goes
# 6.76 MB -> 5.89 MB, which is 357 KB off the release zip, for no trade at all
# -- dead_strip removes only what has no path to it. Mach-O ld64 works at atom
# granularity, so this needs no -ffunction-sections to be effective.
#
# tests/run_all.sh passes against it, which is the check that matters: the mod
# host registers its natives through arrays of function pointers, and those are
# address-taken, so the linker keeps them.
if(APPLE)
    target_link_options(OpenDoctrines PRIVATE -Wl,-dead_strip)
endif()
endif()

target_link_libraries(OpenDoctrines odseal)

# Shaped Devanagari, when the shaper is available. Guarded so a build without
# it still compiles -- src/i18n/Devanagari.cpp reports unavailable and the text
# path falls back to unshaped glyphs.
#
# THIS BELONGS AFTER THE TARGET EXISTS ON EVERY PLATFORM. It was first written
# inside the if(ANDROID) branch above, where it configured and built and linked
# without a word of complaint -- and did nothing on macOS, so Hindi drew its
# halant as a visible mark and looked like a font that had simply been chosen
# badly. A guard that is never entered fails exactly like a guard that is.
if(OD_SHAPING_FOUND)
    target_compile_definitions(OpenDoctrines PRIVATE OD_HAVE_HARFBUZZ)
    target_link_libraries(OpenDoctrines ${OD_HARFBUZZ_TARGET})
endif()
if(APPLE)
    # The bundle's Info.plist and icon are SOURCES, and they live in the source
    # tree. They used to be read out of dist/, which is a build OUTPUT directory
    # and is gitignored -- so they existed on the machine that first made them
    # and in no fresh clone. Configuring macOS then failed with "Info.plist
    # template could not be found", naming a path that had simply never been
    # committed. Nobody noticed because nobody had built macOS from a clean
    # checkout; CI did, the first time it was asked to.
    #
    # The version is substituted rather than written twice. VERSION is the one
    # source of truth (odver.py and the updater both parse it), and a plist
    # carrying its own copy is a plist that drifts.
    configure_file("${CMAKE_SOURCE_DIR}/packaging/macos/Info.plist.in"
                   "${CMAKE_BINARY_DIR}/Info.plist" @ONLY)
    set_target_properties(OpenDoctrines PROPERTIES
        MACOSX_BUNDLE TRUE
        MACOSX_BUNDLE_INFO_PLIST "${CMAKE_BINARY_DIR}/Info.plist"
    )
    # Copy icon.icns into the app bundle's Resources
    set(ICON_SRC "${CMAKE_SOURCE_DIR}/packaging/macos/icon.icns")
    add_custom_command(TARGET OpenDoctrines POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_BUNDLE_CONTENT_DIR:OpenDoctrines>/Resources"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${ICON_SRC}" "$<TARGET_BUNDLE_CONTENT_DIR:OpenDoctrines>/Resources/"
        COMMAND ${CMAKE_COMMAND} -E create_symlink "${CMAKE_SOURCE_DIR}/data" "$<TARGET_BUNDLE_CONTENT_DIR:OpenDoctrines>/data"
    )
elseif(WIN32)
    # WIN32_EXECUTABLE is what stops a console window appearing behind the game.
    # It also makes the linker look for WinMain(), which this program does not
    # have -- it has an ordinary main() -- so the Windows link failed with
    # "unresolved external symbol WinMain". /ENTRY:mainCRTStartup keeps the
    # windowed subsystem and points the entry point back at the CRT startup that
    # calls main(), which is the combination actually wanted.
    set_target_properties(OpenDoctrines PROPERTIES WIN32_EXECUTABLE TRUE)
    if(MSVC)
        target_link_options(OpenDoctrines PRIVATE "/ENTRY:mainCRTStartup")

        # Narrow paths mean UTF-8, not the machine's ANSI code page.
        #
        # Every path here is a std::string handed to fopen, std::ifstream,
        # std::filesystem and miniz. On Windows those bytes are read in the
        # active ANSI code page, which cannot represent most of Unicode -- and
        # the installer puts the game under C:\Users\<name>\, so the player's
        # account name is part of every path the game opens. A name the code
        # page cannot encode makes every open fail, and the game starts with no
        # fonts, maps or scenarios while saying nothing, because each open only
        # returned false. See the manifest for the full note.
        #
        # /MANIFEST:EMBED merges this with the default manifest the linker
        # generates rather than replacing it; supplying one through the .rc
        # instead collides with that default.
        target_link_options(OpenDoctrines PRIVATE
            "/MANIFEST:EMBED"
            "/MANIFESTINPUT:${CMAKE_SOURCE_DIR}/packaging/windows/OpenDoctrines.manifest")
    endif()
    target_sources(OpenDoctrines PRIVATE "${CMAKE_SOURCE_DIR}/data/Icon/resources.rc")
endif()
target_include_directories(OpenDoctrines PRIVATE src tools/map_generator ${CMAKE_CURRENT_BINARY_DIR}/generated)
# Both system raylib (via find_package) and FetchContent create a target named raylib
target_link_libraries(OpenDoctrines raylib)
# raylib's SDL backend links SDL2 itself for its own translation units, but the
# game target also pulls SDL symbols transitively through raylib's headers on
# this path, so name it explicitly. find_package first, pkg-config as the
# fallback distros without the CMake config still answer.
if(OD_HEADLESS_SDL)
    find_package(SDL2 QUIET)
    if(SDL2_FOUND)
        target_link_libraries(OpenDoctrines SDL2::SDL2)
    else()
        find_package(PkgConfig REQUIRED)
        pkg_check_modules(SDL2 REQUIRED sdl2)
        target_link_libraries(OpenDoctrines ${SDL2_LIBRARIES})
        target_include_directories(OpenDoctrines PRIVATE ${SDL2_INCLUDE_DIRS})
    endif()
    target_compile_definitions(OpenDoctrines PRIVATE OD_HEADLESS_SDL=1)
endif()
if(OD_ANGLE)
    # raylib keeps its GRAPHICS_API_* define private, and the game picks its
    # #version 100 shaders on it.
    target_compile_definitions(OpenDoctrines PRIVATE OD_ANGLE=1 GRAPHICS_API_OPENGL_ES2)
    # No OD_ANGLE_DIR: the bundle tools/data/angle.json pins, built by the
    # "ANGLE prebuilts" workflow and checked against its SHA-256.
    if(NOT OD_ANGLE_DIR)
        set(od_angle_fetched "${CMAKE_BINARY_DIR}/angle")
        execute_process(
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/fetch_angle.py" "${od_angle_fetched}"
            RESULT_VARIABLE od_angle_fetch_rc
            ERROR_VARIABLE  od_angle_fetch_err)
        if(NOT od_angle_fetch_rc EQUAL 0)
            message(FATAL_ERROR "OD_ANGLE: no ANGLE to build with.\n${od_angle_fetch_err}")
        endif()
        set(OD_ANGLE_DIR "${od_angle_fetched}")
    endif()
    # The libraries, SwiftShader, its ICD file and (off macOS) the Vulkan
    # loader go beside the game, where the
    # patched GLFW and ANGLE look; the licences into licenses/ANGLE.
    file(GLOB od_angle_libs "${OD_ANGLE_DIR}/*EGL*" "${OD_ANGLE_DIR}/*GLESv2*"
                            "${OD_ANGLE_DIR}/*vk_swiftshader*" "${OD_ANGLE_DIR}/*vulkan*")
    foreach(lib ${od_angle_libs})
        add_custom_command(TARGET OpenDoctrines POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${lib}" "$<TARGET_FILE_DIR:OpenDoctrines>")
    endforeach()
    if(EXISTS "${OD_ANGLE_DIR}/licenses")
        add_custom_command(TARGET OpenDoctrines POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_directory "${OD_ANGLE_DIR}/licenses"
                    "$<TARGET_FILE_DIR:OpenDoctrines>/licenses/ANGLE")
    endif()
endif()
if(OD_DESKTOP_SDL)
    target_link_libraries(OpenDoctrines ${OD_SDL_TARGET})
    target_compile_definitions(OpenDoctrines PRIVATE OD_DESKTOP_SDL=1)
    if(OD_SDL_TARGET STREQUAL "SDL2::SDL2")
        target_compile_definitions(OpenDoctrines PRIVATE OD_SDL2=1)
    endif()
    # THE SYSTEM GL, BY NAME. MapRenderer asks the driver for its texture
    # ceiling with glGetIntegerv directly. On GLFW raylib links the system GL
    # for its own use and that call rode along; raylib's SDL backend loads GL
    # through SDL at run time and links none, so the game names it here --
    # libOpenGL (GLVND) on Linux, which the .deb already depends on, and
    # opengl32 on Windows. A software-rendered build has no GL to link.
    if(OD_SOFTWARE_RENDER)
        target_compile_definitions(OpenDoctrines PRIVATE OD_SOFTWARE_RENDER=1)
    elseif(OD_GLES)
        # The ES shader variants, chosen on raylib's own define (see OD_GLES
        # above); and the GLES library for the one GL call the game makes itself.
        target_compile_definitions(OpenDoctrines PRIVATE GRAPHICS_API_OPENGL_ES2=1 OD_GLES=1)
        find_package(OpenGL REQUIRED COMPONENTS GLES2)
        target_link_libraries(OpenDoctrines OpenGL::GLES2)
    else()
        find_package(OpenGL REQUIRED)
        target_link_libraries(OpenDoctrines OpenGL::GL)
    endif()
endif()
# A world loaded at 1/N resolution (src/map/RasterScale.h), for platforms
# that cannot hold the full 8192x4096 one. 1 is the full world.
set(OD_MAP_DIVISOR 1 CACHE STRING "Load worlds at 1/N raster resolution: 1, 2, 4 or 8")
target_compile_definitions(OpenDoctrines PRIVATE OD_MAP_DIVISOR=${OD_MAP_DIVISOR})
if(OD_DOS)
    # See OD_DOS above. On DJGPP the thread-less std::mutex shim goes into every
    # C++ file; a host build has real ones and only takes the single-threaded
    # paths, which is what lets CI check those on Linux.
    target_sources(OpenDoctrines PRIVATE src/platform/dos/NoAudio.cpp)
    target_compile_definitions(OpenDoctrines PRIVATE OD_DOS=1 OD_NO_THREADS=1 OD_SOFTWARE_RENDER=1)
    if(DJGPP)
        # What DJGPP's libraries leave out (DosCompat.h, NoThreads.h) and the
        # network headers it has none of (include/: every call fails).
        target_include_directories(OpenDoctrines BEFORE PRIVATE src/platform/dos/include)
        # libm: DJGPP keeps the C99 maths (round, lround, ...) apart from libc,
        # and raylib's memory platform, unlike its desktop ones, names no -lm.
        target_link_libraries(OpenDoctrines m)
        target_compile_options(OpenDoctrines PRIVATE
            -include${CMAKE_CURRENT_SOURCE_DIR}/src/platform/dos/DosCompat.h
            $<$<COMPILE_LANGUAGE:CXX>:-include${CMAKE_CURRENT_SOURCE_DIR}/src/platform/dos/NoThreads.h>)
    endif()
endif()
if(OD_UEFI)
    # See OD_UEFI above. The entry point, the image relocating itself, and
    # newlib's system calls; the DOS build's stand-in network headers (every
    # call fails), over src/platform/uefi/include, which has what DJGPP's own
    # headers give those stand-ins and newlib does not; the thread-less
    # std::mutex, as on DJGPP, because libstdc++ here has no gthreads.
    target_sources(OpenDoctrines PRIVATE
        src/platform/uefi/crt0.S src/platform/uefi/reloc.c
        src/platform/uefi/entry.c src/platform/uefi/syscalls.c
        src/platform/dos/NoAudio.cpp src/platform/newlib_posix_stubs.cpp)
    # Runs before the image's own relocations are applied: nothing that could
    # touch the GOT or the vector registers the firmware still expects kept.
    set_source_files_properties(src/platform/uefi/reloc.c PROPERTIES COMPILE_OPTIONS "-mgeneral-regs-only")
    target_compile_definitions(OpenDoctrines PRIVATE OD_UEFI=1 OD_NO_THREADS=1 OD_SOFTWARE_RENDER=1)
    target_include_directories(OpenDoctrines BEFORE PRIVATE
        src/platform/uefi src/platform/dos/include src/platform/uefi/include)
    target_compile_options(OpenDoctrines PRIVATE
        $<$<COMPILE_LANGUAGE:CXX>:-include${CMAKE_CURRENT_SOURCE_DIR}/src/platform/dos/NoThreads.h>)
endif()
if(OD_WII)
    # See OD_WII above. NoAudio.cpp is the DOS build's, and is not DOS-specific:
    # raylib's audio API as no-ops. The .dol is what the Homebrew Channel runs.
    target_sources(OpenDoctrines PRIVATE src/platform/dos/NoAudio.cpp)
    target_compile_definitions(OpenDoctrines PRIVATE OD_WII=1 OD_SOFTWARE_RENDER=1)
    # libogc has the BSD socket headers but, as newlib on the Vita, not
    # dlfcn.h, sys/mman.h, ifaddrs.h or sys/un.h: the Vita's stand-ins (see
    # "THE PS VITA") serve here unchanged -- every call they answer fails.
    target_include_directories(OpenDoctrines BEFORE PRIVATE src/platform/vita-include)
    target_sources(OpenDoctrines PRIVATE src/platform/newlib_posix_stubs.cpp src/platform/wii/atomic64.c)
    target_link_libraries(OpenDoctrines wiikeyboard fat)
    ogc_create_dol(OpenDoctrines)
endif()
if(OD_3DS)
    # See OD_3DS above. The ELF is made a .3dsx (with its icon and name) by
    # tools/n3ds_package.py, which runs devkitPro's smdhtool and 3dsxtool.
    # OD_NO_THREADS: the single-threaded paths DOS takes; std::mutex is real.
    target_sources(OpenDoctrines PRIVATE src/platform/dos/NoAudio.cpp)
    target_compile_definitions(OpenDoctrines PRIVATE OD_3DS=1 OD_NO_THREADS=1 OD_SOFTWARE_RENDER=1)
    target_include_directories(OpenDoctrines BEFORE PRIVATE src/platform/vita-include)
    target_sources(OpenDoctrines PRIVATE src/platform/newlib_posix_stubs.cpp)
    target_link_libraries(OpenDoctrines ctru m)
endif()
if(OD_RISCOS)
    # See OD_RISCOS above. The ELF is made an AIF executable (!RunImage) and put
    # in an application directory by tools/riscos_package.py.
    target_sources(OpenDoctrines PRIVATE src/platform/dos/NoAudio.cpp src/platform/riscos/dl_stubs.c)
    target_compile_definitions(OpenDoctrines PRIVATE OD_RISCOS=1 OD_NO_THREADS=1 OD_SOFTWARE_RENDER=1)
    # UnixLib lacks only ifaddrs.h of the headers the game includes.
    target_include_directories(OpenDoctrines BEFORE PRIVATE src/platform/riscos-include)
    target_link_libraries(OpenDoctrines m)
endif()
if(WIN32)
    # GetOpenFileNameW/GetSaveFileNameW, the map editor's import/export pickers
    # (src/util/FileDialog.cpp). raylib does not pull comdlg32 in for us.
    target_link_libraries(OpenDoctrines comdlg32)
endif()

# --- Dedicated server ---
#
# THE SAME SOURCE, WITHOUT A GRAPHICS CARD.
#
# A server runs on a VPS: no GPU, no display, often no libGL. The game cannot,
# because Game::init() calls InitWindow() in every mode and raylib refuses
# without an OpenGL 3.3 context. So the server is a second BINARY, not a second
# codebase: it compiles the very same simulation sources and links
# src/server/ServerRaylib*.cpp INSTEAD OF libraylib.
#
# That is the whole trick, and it is worth being explicit about why it is done
# this way. The host is the authority for combat, economy and turn resolution,
# so a server carrying its own copy of those rules would not fail as a bug you
# could find -- it would be a game that disagreed with itself depending on who
# hosted. Sharing the source makes that impossible by construction.
#
# raylib's HEADERS are used (the types must match the client exactly); its
# library is not linked, and neither is GLFW, GL or an audio backend. A raylib
# call with no server implementation is a LINK error naming the symbol, which
# is the property that keeps the graphics layer out.
if(NOT EMSCRIPTEN AND NOT ANDROID AND NOT OD_DOS AND NOT OD_UEFI AND NOT OD_WII AND NOT OD_3DS AND NOT OD_RISCOS)
    set(SERVER_SOURCES ${GAME_SOURCES})
    list(REMOVE_ITEM SERVER_SOURCES main.cpp)
    list(APPEND SERVER_SOURCES
        src/Game_Server.cpp                # the host loop, with nobody at the keyboard
        src/server/ServerMain.cpp
        src/server/ServerConfig.cpp
        src/server/ServerConsole.cpp
        src/server/ServerRaylib.cpp        # hand-written: images, files, text, time
        src/server/ServerRaylibStubs.cpp)  # generated: the drawing half, as no-ops

    add_executable(OpenDoctrinesServer ${SERVER_SOURCES})
    target_link_libraries(OpenDoctrinesServer odseal)
    target_compile_definitions(OpenDoctrinesServer PRIVATE OD_SERVER=1)
    target_include_directories(OpenDoctrinesServer PRIVATE src tools/map_generator ${CMAKE_CURRENT_BINARY_DIR}/generated)
    # raylib's headers without raylib. Taken from the target's own interface so
    # this works whether raylib was found system-wide or fetched.
    target_include_directories(OpenDoctrinesServer PRIVATE
        $<TARGET_PROPERTY:raylib,INTERFACE_INCLUDE_DIRECTORIES>)

    if(OD_NET_BACKEND STREQUAL "mbedtls")
        target_link_libraries(OpenDoctrinesServer
                              MbedTLS::mbedtls MbedTLS::mbedx509 MbedTLS::mbedcrypto)
        target_compile_definitions(OpenDoctrinesServer PRIVATE OD_ENABLE_NET=1)
    endif()
    target_compile_definitions(OpenDoctrinesServer PRIVATE
                               OD_ACCOUNT_ISSUER="${OD_ACCOUNT_ISSUER}")
    if(OD_P2P_DEFS)
        target_link_libraries(OpenDoctrinesServer ${OD_P2P_LIBS})
        target_compile_definitions(OpenDoctrinesServer PRIVATE ${OD_P2P_DEFS})
    endif()
    if(WIN32)
        target_link_libraries(OpenDoctrinesServer ws2_32 comdlg32)
    endif()
    if(UNIX AND NOT APPLE AND NOT OD_SCRATCH)
        find_package(Threads REQUIRED)
        target_link_libraries(OpenDoctrinesServer Threads::Threads)
    endif()
    if(OD_SCRATCH)
        # See OD_SCRATCH above. The thread-less std::mutex DOS uses (this
        # libstdc++ has no gthreads), worlds at 1/8 resolution, and AI nets
        # that play but cannot train (no Adam moments: 6 of the model's 9 MB).
        target_compile_definitions(OpenDoctrinesServer PRIVATE
            OD_SCRATCH=1 OD_NO_THREADS=1 OD_MAP_DIVISOR=8 OD_NN_INFERENCE_ONLY=1)
        target_compile_options(OpenDoctrinesServer PRIVATE
            -include${CMAKE_CURRENT_SOURCE_DIR}/src/platform/scratch/ScratchCompat.h
            $<$<COMPILE_LANGUAGE:CXX>:-include${CMAKE_CURRENT_SOURCE_DIR}/src/platform/dos/NoThreads.h>)
        target_include_directories(OpenDoctrinesServer BEFORE PRIVATE src/platform/scratch/include)
        # alloc.cpp and strtod.cpp stand in for the two slow parts of uClibc
        # a load spends its time in (see each file).
        target_sources(OpenDoctrinesServer PRIVATE src/platform/scratch/atomic.c
            src/platform/scratch/ScratchScreen.cpp src/Game_ScratchScreen.cpp
            src/platform/scratch/alloc.cpp src/platform/scratch/strtod.cpp)
        target_link_options(OpenDoctrinesServer PRIVATE
            -Wl,--wrap=strtod -Wl,--wrap=strtof)
    endif()
    if(OD_RTEMS)
        # See OD_RTEMS above: RTEMS's configuration and first thread, and the
        # game's data linked in as one tar archive, packed at build time.
        find_package(Python3 COMPONENTS Interpreter REQUIRED)
        set(_od_rtems_tar "${CMAKE_CURRENT_BINARY_DIR}/od-rtems-data.tar")
        file(GLOB_RECURSE _od_rtems_data CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/data/*")
        add_custom_command(OUTPUT "${_od_rtems_tar}"
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/rtems/pack_data.py"
                    "${CMAKE_CURRENT_SOURCE_DIR}/data" "${_od_rtems_tar}"
            DEPENDS ${_od_rtems_data} "${CMAKE_CURRENT_SOURCE_DIR}/tools/rtems/pack_data.py"
            COMMENT "Packing data/ for the RTEMS image")
        target_sources(OpenDoctrinesServer PRIVATE
            src/platform/rtems/init.c src/platform/rtems/data.S
            src/platform/rtems/unlinkat.c)
        target_link_options(OpenDoctrinesServer PRIVATE
            -Wl,--wrap=opendir -Wl,--wrap=closedir)
        set_source_files_properties(src/platform/rtems/data.S PROPERTIES
            COMPILE_DEFINITIONS "OD_RTEMS_TAR=\"${_od_rtems_tar}\""
            OBJECT_DEPENDS "${_od_rtems_tar}")
        set_source_files_properties(src/platform/rtems/init.c PROPERTIES
            COMPILE_DEFINITIONS "OD_RTEMS_ARGS=\"${OD_RTEMS_ARGS}\"")
        target_compile_definitions(OpenDoctrinesServer PRIVATE OD_RTEMS=1)
        target_include_directories(OpenDoctrinesServer PRIVATE src/platform/rtems/include)
    endif()
    if(APPLE)
        # The same power assertion the AI trainer takes (Game_AITrain.cpp), and
        # a server wants it more than the trainer does: an unattended host that
        # let the Mac sleep would drop every player on it.
        target_link_libraries(OpenDoctrinesServer
                              "-framework IOKit" "-framework CoreFoundation")
    endif()

    # --- The same server, with a window ---
    #
    # A SECOND target and not a flag, because the headless one links no raylib
    # at all and that is the property worth protecting: it is what lets it run
    # in a container. This one links real raylib over the same server core --
    # the same serverBegin/serverTick/serverEnd, the same config and console.
    #
    # It exists for the two places with no terminal to read: somebody
    # double-clicking a server on their own machine, and Android.
    set(SERVER_UI_SOURCES ${GAME_SOURCES})
    list(REMOVE_ITEM SERVER_UI_SOURCES main.cpp)
    list(APPEND SERVER_UI_SOURCES
        src/Game_Server.cpp
        src/server/ServerUIMain.cpp
        src/server/ServerConfig.cpp
        src/server/ServerConsole.cpp)
    add_executable(OpenDoctrinesServerUI EXCLUDE_FROM_ALL ${SERVER_UI_SOURCES})
    target_compile_definitions(OpenDoctrinesServerUI PRIVATE
                               OD_ACCOUNT_ISSUER="${OD_ACCOUNT_ISSUER}")
    target_include_directories(OpenDoctrinesServerUI PRIVATE src tools/map_generator ${CMAKE_CURRENT_BINARY_DIR}/generated)
    target_link_libraries(OpenDoctrinesServerUI raylib)
    # Built from GAME_SOURCES; see the note at that list.
    target_link_libraries(OpenDoctrinesServerUI odseal)
    if(OD_NET_BACKEND STREQUAL "mbedtls")
        target_link_libraries(OpenDoctrinesServerUI
                              MbedTLS::mbedtls MbedTLS::mbedx509 MbedTLS::mbedcrypto)
        target_compile_definitions(OpenDoctrinesServerUI PRIVATE OD_ENABLE_NET=1)
    endif()
    if(OD_P2P_DEFS)
        target_link_libraries(OpenDoctrinesServerUI ${OD_P2P_LIBS})
        target_compile_definitions(OpenDoctrinesServerUI PRIVATE ${OD_P2P_DEFS})
    endif()
    if(WIN32)
        target_link_libraries(OpenDoctrinesServerUI ws2_32 comdlg32)
    endif()
    # The same MapRenderer, so the same direct glGetIntegerv: on the SDL
    # backend nothing links GL for it but this (see the game's own link above).
    # A software-rendered build has none, and its MapRenderer does not ask.
    if(OD_DESKTOP_SDL AND OD_SOFTWARE_RENDER)
        target_compile_definitions(OpenDoctrinesServerUI PRIVATE OD_SOFTWARE_RENDER=1)
    elseif(OD_DESKTOP_SDL)
        find_package(OpenGL REQUIRED)
        target_link_libraries(OpenDoctrinesServerUI OpenGL::GL)
    endif()
    if(APPLE)
        target_link_libraries(OpenDoctrinesServerUI
                              "-framework IOKit" "-framework CoreFoundation")
    endif()
endif()

if(OD_NET_BACKEND STREQUAL "mbedtls")
    target_link_libraries(OpenDoctrines MbedTLS::mbedtls MbedTLS::mbedx509 MbedTLS::mbedcrypto)
    target_compile_definitions(OpenDoctrines PRIVATE OD_ENABLE_NET=1)
elseif(OD_NET_BACKEND STREQUAL "browser")
    target_link_libraries(OpenDoctrines MbedTLS::mbedcrypto)
    target_compile_definitions(OpenDoctrines PRIVATE OD_ENABLE_NET=1 OD_WEB_SEAL=1)
endif()

# The account service is NOT passed as a define. It reaches the compiler as
# generated/AccountIssuer.h instead: as a -D the value crossed a Makefile and
# a shell, and on Linux arrived four characters short. See src/AccountIssuer.h.in.

if(OD_P2P_DEFS)
    target_link_libraries(OpenDoctrines ${OD_P2P_LIBS})
    target_compile_definitions(OpenDoctrines PRIVATE ${OD_P2P_DEFS})
endif()

if(OD_GDTL_DEFS)
    target_link_libraries(OpenDoctrines ${OD_GDTL_LIBS})
    target_compile_definitions(OpenDoctrines PRIVATE ${OD_GDTL_DEFS})
endif()

if(OD_ODMCL_DEFS)
    target_link_libraries(OpenDoctrines ${OD_ODMCL_LIBS})
    target_compile_definitions(OpenDoctrines PRIVATE ${OD_ODMCL_DEFS})
endif()

if(OD_MODS_BACKEND STREQUAL "wamr")
    target_link_libraries(OpenDoctrines vmlib)
    target_compile_definitions(OpenDoctrines PRIVATE OD_MODS_WAMR=1)
elseif(OD_MODS_BACKEND STREQUAL "web")
    target_compile_definitions(OpenDoctrines PRIVATE OD_MODS_WEB=1)
endif()

# What a shipped copy of data/ contains.
#
# An ALLOWLIST, for the reason tools/release.py gives about the zips: with a
# denylist the next new kind of local state -- a cache, an export folder, the
# cloudflared binary the game downloads for itself -- ships to players because
# nobody remembered to exclude it. Unlisted is absent, and adding content is a
# deliberate edit. Installing all of data/ put the developer's own saves,
# settings and locally installed mods inside every installer; it mattered less
# when this landed in a share/ nothing read, and not at all once it landed
# where the game actually looks.
#
# KEEP IN STEP WITH DATA_ALLOWLIST IN tools/release.py. That list is the
# authority -- it is what the zips are built from -- and an installer that
# disagrees with the zip is two different games under one version number.
#
# Entries may name a path inside data/, not only a top-level item. ai/model.bin
# is one: data/ai is the trainer's workspace as well as the home of the shipped
# model, so listing "ai" shipped every per-worker checkpoint and hand-made
# backup that training happened to leave there -- 125 MB installed against the
# 12 MB the game reads. Naming the file keeps this list an allowlist all the
# way down.
#
# It lives HERE, above the Emscripten block, because the web preload is built
# from it too. The install rules that also read it are much further down.
set(OD_SHIPPED_DATA STDmaps audio flags fonts icons symbols licenses certs comms
                    # THE GAME'S WORDS. Both of these were missing, and the
                    # failure was silent in the way this list's own comment
                    # below warns about -- except in reverse: not a stale name
                    # that matches nothing, but a real directory nobody listed.
                    #
                    #   lang/    od::i18n::setLanguage() opens
                    #            data/lang/<code>.json and returns false when
                    #            it is not there, so every language in the
                    #            picker answered "That language could not be
                    #            loaded" and the interface stayed English.
                    #   dialog/  the tutorial and every character exchange read
                    #            data/dialog/<lang>/<script>.oddlg. Without it
                    #            Game_TutorialWalk finds no route to run and
                    #            the tutorial does nothing.
                    #
                    # A developer never sees either: the working tree has data/
                    # next to the binary, whole. Only a packaged copy -- the web
                    # preload and the installers, both built from this list --
                    # is missing them. 3.2 MB together.
                    lang dialog
                    # Random events (experimental, off by default): the game
                    # reads data/events/<set>.json at turn time, so the directory
                    # ships to let a world that turns the feature on find it.
                    # Arrived with events-scaffold; check_shipped_data.py flags a
                    # tracked data/ directory that neither ships nor is user data.
                    events
                    # The built-in menu themes (.odmenu): Classic, which every
                    # theme builds on, so without it no menu theme loads at all.
                    # A player's own themes live in data/themes/, not here.
                    menus
                    docs
                    ai/model.bin tips.json credits.txt policies.json
                    # Missing from 1.2.2a on every platform: the Districts tab
                    # listed no laws, parties were absent, and the installers
                    # decoded the full map for the menu. release.py had its own
                    # list and it disagreed with this one, which the comment
                    # further down said must not happen and nothing checked.
                    # tools/check_shipped_data.py checks it now.
                    district_laws.json parties.json menu_bg.png
                    # The menu's splash line and its seasonal ones. Absent,
                    # odsplash::pick() draws from an empty list and the menu is
                    # silently plain -- nothing fails, the feature is just not
                    # there. It was added to release.py's list first, which is
                    # exactly the disagreement check_shipped_data.py exists to
                    # catch, and it caught it.
                    splashes.json)

# ── Android: stage the APK's assets, and list them ──
#
# An APK's assets cannot be ENUMERATED. AAssetManager opens a known name; it
# does not answer "what is in here", and raylib's LoadDirectoryFiles does not
# work on assets either. The save browser, the map browser and the mod list all
# walk directories, so the game copies everything it ships out to internal
# storage on first run and then works against an ordinary filesystem -- which
# also solves writes, since internal storage is the only place an Android app
# may write at all.
#
# That copy needs a list of what to copy, so one is generated here from
# OD_SHIPPED_DATA -- the same allowlist the web preload and the installers use,
# so Android cannot drift into shipping a different set of files than the other
# platforms.
if(ANDROID)
    set(OD_ANDROID_ASSETS "${CMAKE_BINARY_DIR}/assets")
    file(REMOVE_RECURSE "${OD_ANDROID_ASSETS}")
    file(MAKE_DIRECTORY "${OD_ANDROID_ASSETS}")
    set(OD_ASSET_MANIFEST "")
    foreach(item IN LISTS OD_SHIPPED_DATA)
        if(IS_DIRECTORY "${CMAKE_SOURCE_DIR}/data/${item}")
            file(COPY "${CMAKE_SOURCE_DIR}/data/${item}"
                 DESTINATION "${OD_ANDROID_ASSETS}")
        else()
            get_filename_component(od_sub "${item}" DIRECTORY)
            file(COPY "${CMAKE_SOURCE_DIR}/data/${item}"
                 DESTINATION "${OD_ANDROID_ASSETS}/${od_sub}")
        endif()
    endforeach()

    # Every staged file, relative to the assets root, one per line.
    file(GLOB_RECURSE od_staged RELATIVE "${OD_ANDROID_ASSETS}" "${OD_ANDROID_ASSETS}/*")
    foreach(f IN LISTS od_staged)
        # macOS leaves .DS_Store in every directory it has been looked at with
        # Finder. Shipping them is harmless but they are noise in the manifest
        # and weight in the APK, and one of them appearing in a map folder has
        # confused a directory scan before.
        # AAPT2 SKIPS ANYTHING DOT-PREFIXED, file or directory, and says nothing
        # about it. A manifest listing what aapt2 declined to package produces a
        # first run that reports 60 assets it cannot read -- measured, with
        # flags/.orig/*.svg, which are editing leftovers the game never loads.
        # Matching aapt2's own rule here keeps the two in step, and the CI
        # asserts every manifest entry exists in the APK.
        get_filename_component(od_leaf "${f}" NAME)
        string(FIND "${f}" "/." od_hidden_dir)
        string(FIND "${od_leaf}" "." od_leaf_dot)
        if(od_leaf_dot EQUAL 0 OR NOT od_hidden_dir EQUAL -1)
            file(REMOVE "${OD_ANDROID_ASSETS}/${f}")
        else()
            string(APPEND OD_ASSET_MANIFEST "${f}\n")
        endif()
    endforeach()
    file(WRITE "${OD_ANDROID_ASSETS}/assets_manifest.txt" "${OD_ASSET_MANIFEST}")
    list(LENGTH od_staged od_staged_n)
    message(STATUS "Android assets staged: ${od_staged_n} file(s) -> ${OD_ANDROID_ASSETS}")
endif()

if(EMSCRIPTEN)
    set_target_properties(OpenDoctrines PROPERTIES SUFFIX ".html")

    # shell.html IS an input to the link, and CMake cannot see that: --shell-file
    # is just a string inside LINK_OPTIONS. Editing the shell -- which is where
    # the touch handling, the gamepad-visible canvas and the failure message all
    # live -- therefore relinked NOTHING, and the built page silently stayed on
    # the previous version. Found by shipping a long-press handler and watching
    # it not exist in build-web/index.html.
    # The shell is STAMPED, not copied. Its Discord Activity prologue needs two
    # values the page cannot ask the wasm for, because it runs before the wasm:
    # which account service to route through Discord's proxy, and which Discord
    # application this build belongs to. Writing them into shell.html by hand
    # would be a second copy of each -- and the copy nobody updates is the one
    # that is wrong -- so they are substituted here from the one definition of
    # each that already exists.
    #
    # string(REPLACE) rather than configure_file(): the shell contains CSS
    # @keyframes, and @-delimited substitution would treat that as a variable.
    set(OD_WEB_SHELL_IN  "${CMAKE_SOURCE_DIR}/shell.html")
    set(OD_WEB_SHELL_OUT "${CMAKE_CURRENT_BINARY_DIR}/shell.stamped.html")
    file(READ "${OD_WEB_SHELL_IN}" od_shell_text)
    string(REPLACE "__OD_ACCOUNT_ISSUER__" "${OD_ACCOUNT_ISSUER}" od_shell_text "${od_shell_text}")
    string(REPLACE "__OD_DISCORD_APP_ID__" "${OD_DISCORD_APP_ID}" od_shell_text "${od_shell_text}")
    file(GENERATE OUTPUT "${OD_WEB_SHELL_OUT}" CONTENT "${od_shell_text}")
    # file(READ) happens at configure time and CMake cannot see that on its own,
    # so editing the shell would leave a stale stamped copy -- the very bug the
    # LINK_DEPENDS below was added to fix, reintroduced one layer up.
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${OD_WEB_SHELL_IN}")

    set_property(TARGET OpenDoctrines APPEND PROPERTY LINK_DEPENDS
                 "${OD_WEB_SHELL_OUT}")

    # Stage exactly what ships, and preload THAT.
    #
    # --preload-file took ${CMAKE_SOURCE_DIR}/data wholesale, with three
    # --exclude-file patterns trimming it. That is a denylist, and it is the one
    # place in this project that still was: everything not named got in. On CI,
    # cloning fresh, that is only the shipped content. On a working copy it is
    # also the developer's saves, their config.json, their locally installed
    # mods -- and data/account.json, which is a SIGNED SESSION TOKEN for the
    # multiplayer account service. All of it baked into OpenDoctrines.data and
    # served to every player who opens the page.
    #
    # So the same OD_SHIPPED_DATA the installers use decides this too. Anything
    # unlisted cannot reach the web build however the machine that built it
    # happens to be arranged.
    #
    # Staged at CONFIGURE time because --preload-file is read at link time and
    # the directory has to exist by then. The cost is that adding a file to
    # data/ needs cmake re-run before the web build sees it; that is a fair
    # trade for a package that cannot leak.
    set(OD_WEB_DATA "${CMAKE_BINARY_DIR}/web-data")
    file(REMOVE_RECURSE "${OD_WEB_DATA}")
    foreach(item IN LISTS OD_SHIPPED_DATA)
        if(NOT EXISTS "${CMAKE_SOURCE_DIR}/data/${item}")
            message(FATAL_ERROR
                "OD_SHIPPED_DATA names data/${item}, which does not exist.")
        endif()
        get_filename_component(od_web_parent "${item}" DIRECTORY)
        file(COPY "${CMAKE_SOURCE_DIR}/data/${item}"
             DESTINATION "${OD_WEB_DATA}/${od_web_parent}")
    endforeach()

    # data/flags/.orig/ is editing leftovers -- the pre-edit copies of the SVGs
    # somebody touched up -- and the game never opens them. The Android staging
    # further up drops them because aapt2 skips dot-directories and a manifest
    # listing files aapt2 declined is a first run reporting 60 unreadable
    # assets. Nothing dropped them here, so 1.4 MB of superseded artwork was
    # inside the package every browser visitor waits on.
    file(REMOVE_RECURSE "${OD_WEB_DATA}/flags/.orig")

    # ── AND THE FINDER'S LEFTOVERS ──
    #
    # macOS writes a .DS_Store into every directory it has been looked at with
    # Finder, and the staging step copies whole directories, so two of them
    # were inside the package every browser visitor waits on. The Android
    # staging already drops dot-files, because aapt2 skips them silently and a
    # manifest listing what aapt2 declined produces a first run reporting
    # unreadable assets. Nothing dropped them here.
    #
    # They are 12 KB, so this is not about the bytes: it is that the contents
    # of the package should be decided by OD_SHIPPED_DATA and not by which
    # folders the developer happened to open in Finder. Deleting the two that
    # exist today would fix this build and nothing after it.
    file(GLOB_RECURSE od_web_junk "${OD_WEB_DATA}/.DS_Store")
    if(od_web_junk)
        file(REMOVE ${od_web_junk})
    endif()

    # The font, cut down to the characters that can actually be drawn.
    #
    # unifont.ttf is 11 MB because Unifont covers the whole BMP. Game::init()
    # rasterises about six hundred codepoints out of it -- Latin, Latin
    # Extended-A, Cyrillic, a dozen punctuation marks -- into a single atlas,
    # and a glyph outside that list is unreachable at runtime however complete
    # the file is. Every browser visitor was therefore downloading 11 MB, before
    # the menu drew, to render 600 characters. Subsetting it is 150 KB, byte-for
    # -byte the same glyphs, and it is the single largest saving on this page.
    #
    # The STAGED copy only. data/fonts/unifont.ttf is untouched and every
    # desktop and Android build still ships the complete font -- there is no
    # download to pay for there, and the full file costs them nothing but disk.
    #
    # DEGRADES: without fontTools the script exits non-zero having written
    # nothing, and the build carries on with the full font. That is a fat page,
    # not a broken one, which is the right way round for a missing dev tool --
    # but it IS worth having, so CI installs it (see .github/workflows).
    # CACHED outside the staging directory, and regenerated only when the source
    # font is newer. The staging above wipes and re-copies on every configure,
    # but file(COPY) preserves timestamps, so the staged tree only changes when
    # data/ does -- and the link below depends on that tree. Writing a freshly
    # timestamped font into it on every configure would force a full wasm relink
    # every time anyone ran cmake, which is minutes for a file that did not
    # change.
    set(OD_WEB_CACHE "${CMAKE_BINARY_DIR}/od-web-cache")
    file(MAKE_DIRECTORY "${OD_WEB_CACHE}")
    set(od_font_src "${CMAKE_SOURCE_DIR}/data/fonts/unifont.ttf")
    set(od_font_sub "${OD_WEB_CACHE}/unifont-subset.ttf")
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
        if(NOT EXISTS "${od_font_sub}" OR "${od_font_src}" IS_NEWER_THAN "${od_font_sub}")
            execute_process(
                COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/subset_font.py"
                        "${od_font_src}" "${od_font_sub}"
                RESULT_VARIABLE od_subset_rc
                OUTPUT_QUIET ERROR_VARIABLE od_subset_err)
            if(NOT od_subset_rc EQUAL 0)
                file(REMOVE "${od_font_sub}")
                message(WARNING
                    "Web: shipping the FULL 11 MB unifont.ttf -- tools/subset_font.py "
                    "could not run (pip install fonttools). The page still works; it "
                    "is ~11 MB heavier than it needs to be. Reason: ${od_subset_err}")
            endif()
        endif()
        if(EXISTS "${od_font_sub}")
            file(SIZE "${od_font_src}" od_font_was)
            file(SIZE "${od_font_sub}" od_font_now)
            file(COPY "${od_font_sub}" DESTINATION "${OD_WEB_CACHE}/staged")
            file(RENAME "${OD_WEB_CACHE}/staged/unifont-subset.ttf"
                        "${OD_WEB_DATA}/fonts/unifont.ttf")
            math(EXPR od_font_was "${od_font_was} / 1048576")
            math(EXPR od_font_now "${od_font_now} / 1024")
            message(STATUS "Web: unifont subset ${od_font_was} MB -> ${od_font_now} KB")

            # ── AND THE WHOLE FONT, FOR THE SCRIPTS THE SUBSET CANNOT DRAW ──
            #
            # The subset keeps Latin, Greek, Cyrillic and punctuation. That was
            # the whole interface when it was written; it is not now. The game
            # offers twenty-one languages, and Japanese, Chinese, Korean and
            # Arabic have not one glyph between them in a 147 KB file -- so
            # choosing one of those left a menu of blanks, with no way to read
            # your way back out of it.
            #
            # Widening the subset is the obvious fix and the wrong one: the CJK
            # blocks ARE the eleven megabytes, so every visitor would pay for
            # them and almost none would draw one. So the full font ships too,
            # NOT in the preload, fetched by odEnsureAsset() the first time a
            # language needs a glyph the subset has not got -- the same
            # arrangement the scenarios, the music and the model already use.
            # See Game::reloadFonts().
            #
            # Under a DIFFERENT NAME on purpose. Both files have to coexist in
            # the virtual filesystem, and the preloaded one has to keep the
            # name every platform's reloadFonts() already looks for.
            file(COPY "${od_font_src}" DESTINATION "${OD_WEB_CACHE}/staged-full")
            file(RENAME "${OD_WEB_CACHE}/staged-full/unifont.ttf"
                        "${OD_WEB_DATA}/fonts/unifont-full.ttf")
        endif()
    else()
        message(WARNING "Web: no Python3, so unifont.ttf ships whole (~11 MB).")
    endif()

    # ── THE FALLBACK HAS TO STAGE IT TOO ──
    #
    # Everything above stages unifont-full.ttf only when the SUBSET succeeded,
    # but the copy next to the page below is unconditional -- so a machine
    # without fontTools failed the build outright on a file that was never
    # written, after printing "The page still works". It did not: CI went red
    # here with "Error copying file ... unifont-full.ttf". Staging the whole
    # font under that name costs a duplicate in the degraded path and keeps the
    # build working, which is the trade the warning already claimed to make.
    if(NOT EXISTS "${OD_WEB_DATA}/fonts/unifont-full.ttf")
        file(COPY "${od_font_src}" DESTINATION "${OD_WEB_CACHE}/staged-fallback")
        file(RENAME "${OD_WEB_CACHE}/staged-fallback/unifont.ttf"
                    "${OD_WEB_DATA}/fonts/unifont-full.ttf")
    endif()

    # The menu background, pulled out of the modern-day scenario at build time.
    #
    # initMenuBackground() wants one image, land_sea.png, and its last resort is
    # to open data/STDmaps/map.odmap and extract that one entry. That was free
    # when the archive was in the preload. It is not free now that it is not --
    # the menu would download a 1.6 MB world to draw a backdrop, on a screen
    # whose whole purpose is to appear immediately. Extracting the PNG here
    # gives the menu the same picture for 150 KB and no request.
    #
    # ARCHIVE_EXTRACT because an .odmap is a zip and CMake can read one; no
    # unzip on PATH is assumed. If the entry ever moves the menu simply falls
    # back to the archive as before, so this cannot break the build.
    # Cached for the same reason the font is: a fresh extraction on every
    # configure is a fresh timestamp, and the link depends on this tree.
    # Now data/menu_bg.png, a 4096x2048 single-channel copy of the same picture
    # (tools/make_menu_bg.py). Smaller to download than the full-size PNG, and
    # the menu decodes 8 MB instead of 128 MB -- which on the web is heap that
    # never shrinks again. The extraction stays as the fallback for a tree
    # without it.
    set(od_bg_small "${CMAKE_SOURCE_DIR}/data/menu_bg.png")
    set(od_bg_src "${CMAKE_SOURCE_DIR}/data/STDmaps/map.odmap")
    set(od_bg_out "${OD_WEB_CACHE}/menu_bg/land_sea.png")
    if(EXISTS "${od_bg_small}")
        configure_file("${od_bg_small}" "${OD_WEB_DATA}/menu_bg.png" COPYONLY)
        message(STATUS "Web: menu background from data/menu_bg.png")
    else()
        if(NOT EXISTS "${od_bg_out}" OR "${od_bg_src}" IS_NEWER_THAN "${od_bg_out}")
            file(REMOVE_RECURSE "${OD_WEB_CACHE}/menu_bg")
            file(ARCHIVE_EXTRACT INPUT "${od_bg_src}"
                 DESTINATION "${OD_WEB_CACHE}/menu_bg" PATTERNS "land_sea.png")
        endif()
        if(EXISTS "${od_bg_out}")
            file(COPY "${od_bg_out}" DESTINATION "${OD_WEB_CACHE}/staged")
            file(RENAME "${OD_WEB_CACHE}/staged/land_sea.png"
                        "${OD_WEB_DATA}/menu_bg.png")
            message(STATUS "Web: menu background extracted from map.odmap")
        else()
            message(WARNING "Web: land_sea.png not found in map.odmap -- the menu "
                            "will download a scenario to draw its background.")
        endif()
    endif()

    # The staged tree IS an input to the link, and CMake cannot see that any
    # more than it could see shell.html: --preload-file is a string inside
    # LINK_OPTIONS, read by em++ when it links and by nothing before then. So a
    # configure that changed what ships -- a new exclusion, a subset font, a
    # re-exported map -- rebuilt no source, relinked nothing, and left the
    # PREVIOUS OpenDoctrines.data sitting next to a page that looked rebuilt.
    # Measured: excluding 45 MB of scenarios produced a .data of exactly the
    # same size, twice, before this was understood.
    #
    # file(COPY) above preserves timestamps, so this only fires when data/
    # actually changed.
    file(GLOB_RECURSE od_web_staged "${OD_WEB_DATA}/*")
    set_property(TARGET OpenDoctrines APPEND PROPERTY LINK_DEPENDS ${od_web_staged})

    target_compile_options(OpenDoctrines PRIVATE -fexceptions)
    target_link_options(OpenDoctrines PRIVATE
        "-sUSE_GLFW=3"
        # The browser mod backend has no instruction limit of its own, so a mod
        # hook that loops forever would hang the tab. This installs the gas meter
        # (globalThis.__odWasmMeter) that the backend uses to rewrite a mod's wasm
        # with a fuel counter before instantiation; see src/mods/ModRuntime.cpp
        # (OD_MODS_WEB) and src/mods/wasm_meter.js.
        "SHELL:--pre-js ${CMAKE_CURRENT_SOURCE_DIR}/src/mods/wasm_meter.js"
        # emscripten_websocket_*; the browser does the TLS.
        "-lwebsocket.js"
        # IDBFS, the only filesystem here that outlives the tab. Without
        # this the FS.mount in util/WebPersist.cpp finds no such symbol and
        # every session starts blank. See WebPersist.h.
        "-lidbfs.js"
        # emscripten_fetch(), which is how the web build reaches the account
        # service -- see the browser backend in src/net/HttpClient.cpp. Without
        # this the calls link but the symbol does nothing at runtime.
        "-sFETCH=1"
        # Not optional, and not only for load times: the browser build is
        # single-threaded, so ASYNCIFY is what lets a synchronous-looking call
        # (an account request, a music refill during a blocking load) hand the
        # thread back to the browser and resume.
        # EXCEPTIONS ON, and this is not optional for this codebase.
        #
        # Emscripten's default is DISABLE_EXCEPTION_CATCHING=1: `throw` becomes
        # an abort and every `catch` block is dead code. The loader has
        # twenty-six of them -- nlohmann::json throws on a malformed field and
        # the load is meant to carry on -- and libc++ links its -noexcept
        # variants, whose iostream error paths then reach for handlers that do
        # not exist. Under Asyncify's rewind that surfaces as
        #
        #     RuntimeError: null function
        #       at basic_ostream<...>::__put_num_
        #       at Object.doRewind
        #
        # which says nothing about exceptions, maps, or anything else. It cost
        # every attempt to enter a world on the web build, on every browser.
        "-fexceptions"
        "-sASYNCIFY"
        # Names for the wasm frames. A stack of "wasm-function[474]" says
        # nothing; with this the browser prints the C++ symbol, which is how
        # the null-function trap during a map load was tracked down.
        "--emit-symbol-map"
        # The unwind buffer, NOT the C stack. It holds one entry per frame that
        # is live when something calls emscripten_sleep, and the default is
        # 4 KB -- which is fine for a shallow yield and not fine for a deep one.
        # Signing in yields from the bottom of
        #     run -> account menu -> runJob -> std::function -> httpRequest
        # and overflowing this does not fail gracefully, it aborts the module:
        # the tab dies at the moment of the call and the console shows a wasm
        # trap rather than anything about accounts. The music pump yields from a
        # much shallower place, which is why that one worked and this did not.
        #
        # RAISED AGAIN, FOR THE MAP LOAD. The note above was written for the
        # sign-in path and 64 KB covered it. Loading a world yields from
        # deeper still --
        #     run -> menu -> startNewGame -> updateLoading -> loadFromODM
        #     -> image decode -> the audio pump's yield
        # -- and overflowed it, with exactly the failure described above: no
        # message about maps, just "call_indirect to a signature that does not
        # match" out of Asyncify's own wrapper, because a blown Asyncify stack
        # leaves a garbage function index behind. It cost an iPhone every
        # attempt to enter a world while looking exactly like an out-of-memory
        # kill; it is not one, and the memory settings were never the cause.
        #
        # A megabyte, because the cost is a megabyte and the failure is total.
        "-sASYNCIFY_STACK_SIZE=${OD_WEB_ASYNCIFY_STACK}"
        # THE CALL STACK, which is a different stack from the Asyncify one above
        # and was never set at all.
        #
        # Emscripten's default is 64 KB -- it was 5 MB until 3.1.27 changed it,
        # and a build that never named the setting silently inherited the new
        # figure. Processing a turn does not fit in 64 KB: pressing Process Turn
        # in a browser overwrote the stack cookie and the module aborted with
        # "Stack overflow!", which the page reports as the game having stopped.
        # Every scenario, every country, spectator included, on the first turn.
        #
        # Four megabytes, which is what the desktop gets by default and still a
        # rounding error beside INITIAL_MEMORY. odmod-check already asked for a
        # megabyte of its own for the same reason; the game asked for nothing.
        "-sSTACK_SIZE=${OD_WEB_STACK_SIZE}"
        # The Gearbox ABI has i64 returns (fuel_budget, province_population).
        # Without BigInt they cannot cross the JS boundary that the browser mod
        # backend goes through.
        "-sWASM_BIGINT"
        "-sALLOW_TABLE_GROWTH"
        # The HEAP* views are NOT optional here, and the reason they look it is
        # that emscripten used to export them unconditionally. It stopped, so
        # this build linked cleanly and then died at startup with
        # "Aborted('HEAPF32' was not exported)" the moment raylib's GL layer
        # touched a vertex buffer -- after the audio had loaded, which made it
        # look like an audio problem.
        #
        # HEAPU8 and HEAPU32 are ours (the mod bridge). The rest are raylib's
        # and emscripten's own library JS. They are all views over one buffer,
        # so exporting the set costs nothing and removes a whole class of
        # "worked until it ran" failure.
        "-sEXPORTED_RUNTIME_METHODS=['UTF8ToString','stringToUTF8','HEAP8','HEAPU8','HEAP16','HEAPU16','HEAP32','HEAPU32','HEAP64','HEAPU64','HEAPF32','HEAPF64']"
        # Start small and grow. This asked for 2 GB BEFORE the page drew
        # anything, which is a demand a great many machines simply refuse: a
        # browser tab that cannot get its initial heap does not degrade, it
        # fails, and on the machines that do grant it there is then nothing
        # left for the 128 MB RGBA map images a scenario decodes. Either way
        # the player meets it as a game whose menu works and whose scenarios
        # do not load.
        #
        # ALLOW_MEMORY_GROWTH exists so the initial figure does not have to be
        # the worst case. 512 MB starts on hardware 2 GB turns away, and the
        # ceiling below is unchanged, so a machine that CAN spare 2 GB still
        # gets it -- just when it is needed rather than before the title.
        # ── iOS ──────────────────────────────────────────────────────────
        #
        # These are cache variables because iOS Safari needs different numbers
        # from a desktop browser and the only way to find out which is to build
        # both. Two things are different there:
        #
        #   the INITIAL allocation is refused far more readily. A phone has the
        #   RAM but Safari's per-tab budget is much smaller than a desktop
        #   tab's, and a refused initial heap is not a slow game, it is a blank
        #   canvas.
        #
        #   the MAXIMUM reserves address space whether or not it is used, and
        #   Safari has historically refused to reserve 4 GB at all -- so the
        #   ceiling that costs a desktop nothing is itself the thing that stops
        #   the page loading on a phone.
        #
        # ALLOW_MEMORY_GROWTH means the initial figure need not be the worst
        # case, so the honest default is small initial, ceiling as high as the
        # target browser will actually grant.
        "-sINITIAL_MEMORY=${OD_WEB_INITIAL_MEMORY}"
        "-sALLOW_MEMORY_GROWTH=1"
        "-sMAXIMUM_MEMORY=${OD_WEB_MAXIMUM_MEMORY}"
        "--shell-file" "${OD_WEB_SHELL_OUT}"
        # The STAGED copy, never ${CMAKE_SOURCE_DIR}/data. See the staging step
        # above: preloading the working copy put whatever was lying in data/
        # inside a file served to every player, including data/account.json --
        # a live session token for the multiplayer account service.
        "--preload-file" "${OD_WEB_DATA}@/data"
        # The preload is downloaded in full before the menu draws, so anything
        # in it that the browser cannot use is time the player waits for
        # nothing. What the allowlist cannot express is trimmed here, because
        # these are parts of a directory that ships rather than directories
        # that do not:
        #   audio/midi/ editable sources for the music. The loader scans
        #               audio/music only; see data/audio/README.md.
        #
        # data/tools/ used to need a pattern too -- cloudflared, a 37 MB
        # executable a page can never spawn. It no longer does: the staging step
        # above copies only what OD_SHIPPED_DATA names, and tools/ is not on it.
        #
        # Written as --exclude-file=PATTERN, one argument, NOT as the two
        # arguments em++ also accepts. CMake de-duplicates repeated link
        # options by exact string, so `"--exclude-file" "A" "--exclude-file"
        # "B"` had its second flag collapsed away and emitted as
        # `--exclude-file A B` -- leaving B as a bare argument that em++ then
        # looked for as an input file and failed the link on. Joining the flag
        # to its value makes the two strings different, so neither is dropped.
        "--exclude-file=*/audio/midi/*"
        # The music itself: 52 MB of .ogg, a third of the package, and none of
        # it is needed before the main menu draws. Streamed instead -- Audio.cpp
        # fetches a track the first time it is chosen. The .json SIDECARS stay
        # in the preload deliberately: they are a few KB in total and they are
        # what the index is built from on web, so the mood system knows every
        # track exists before a byte of audio has been downloaded.
        "--exclude-file=*/audio/music/*.ogg"
        # The six scenarios: the largest thing in the package by a wide margin,
        # and the clearest case of paying up front for something optional. A
        # player opens ONE of them, after picking a country, on a screen that
        # already has a loading bar of its own -- so all six were being
        # downloaded before the menu drew, to open at most one of them later.
        # Fetched on demand by odEnsureAsset(); see Game::loadFromODM.
        #
        # The *_thumb.png files and maps_index.json deliberately STAY: they are
        # ~160 KB in total and they are what the new-game browser draws, so the
        # list of worlds is complete and pictured before any world is fetched.
        "--exclude-file=*/STDmaps/*.odmap"
        # ── THE SIXTY-FIVE TRANSLATIONS, OF WHICH A PLAYER READS ONE ──
        #
        # 5.6 MB across 65 files, and it was 46 per cent of everything in the
        # package -- the single largest item left in it, bigger than the flags
        # and five times the fonts. Every browser visitor downloaded sixty-four
        # languages they were never going to open, before the menu drew.
        #
        # setLanguage() now fetches the one it needs through odEnsureAsset(),
        # exactly as the scenarios, the music, the model and the full font
        # already do, so the cost moves from every visitor to the ones who pick
        # a language -- and it is ~150 KB when they do.
        #
        # ENGLISH PAYS NOTHING EITHER WAY. The English text IS the lookup key,
        # so the game never opens en.json at all; it exists for
        # tools/i18n_extract.py. Excluding it costs the default language
        # nothing and saves 106 KB.
        #
        # The *.names.json proper-noun files go with them, by the same rule and
        # the same fetch. Only twenty languages have one.
        "--exclude-file=*/lang/*.json"
        # The trained AI weights, read when a game starts and never before.
        "--exclude-file=*/ai/model.bin"
        # The complete unifont, 11 MB, for the languages the 147 KB subset
        # beside it cannot draw. Only a player who picks one of them pays for
        # it; see the staging step above and Game::reloadFonts().
        "--exclude-file=*/fonts/unifont-full.ttf"
    )

    # ...which means they have to be somewhere fetchable. Copied next to the
    # page under the SAME path they have in the virtual filesystem, so the URL
    # is the VFS path minus its leading slash and neither side has to translate.
    #
    # DEPLOYING: this directory ships with OpenDoctrines.{html,js,wasm,data}.
    # A deployment that uploads only the four files gets a silent game.
    add_custom_command(TARGET OpenDoctrines POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory
                "$<TARGET_FILE_DIR:OpenDoctrines>/data/audio/music"
        COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${CMAKE_SOURCE_DIR}/data/audio/music"
                "$<TARGET_FILE_DIR:OpenDoctrines>/data/audio/music"
        # The scenarios and the model, for the same reason and by the same rule:
        # excluded from the preload above, so they have to be reachable over
        # HTTP at the path the virtual filesystem knows them by.
        #
        # From the STAGED copy, never ${CMAKE_SOURCE_DIR}/data -- the staging
        # step is the allowlist, and copying around it is how a working tree's
        # private files reach a public server. See the note on OD_WEB_DATA.
        COMMAND ${CMAKE_COMMAND} -E make_directory
                "$<TARGET_FILE_DIR:OpenDoctrines>/data/STDmaps"
        COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${OD_WEB_DATA}/STDmaps"
                "$<TARGET_FILE_DIR:OpenDoctrines>/data/STDmaps"
        COMMAND ${CMAKE_COMMAND} -E make_directory
                "$<TARGET_FILE_DIR:OpenDoctrines>/data/ai"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${OD_WEB_DATA}/ai/model.bin"
                "$<TARGET_FILE_DIR:OpenDoctrines>/data/ai/model.bin"
        # The translations, excluded from the preload above and fetched one at
        # a time by setLanguage(). Deployed whole because which one is wanted
        # is the player's choice, made at runtime.
        COMMAND ${CMAKE_COMMAND} -E make_directory
                "$<TARGET_FILE_DIR:OpenDoctrines>/data/lang"
        COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${OD_WEB_DATA}/lang"
                "$<TARGET_FILE_DIR:OpenDoctrines>/data/lang"
        # The full font, excluded from the preload above and therefore needing
        # to be reachable over HTTP at the path the virtual filesystem knows it
        # by, exactly like the scenarios and the model.
        COMMAND ${CMAKE_COMMAND} -E make_directory
                "$<TARGET_FILE_DIR:OpenDoctrines>/data/fonts"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${OD_WEB_DATA}/fonts/unifont-full.ttf"
                "$<TARGET_FILE_DIR:OpenDoctrines>/data/fonts/unifont-full.ttf"
        # The favicon shell.html asks for. It has to be a real file NEXT TO the
        # page, not the copy inside data/: a <link rel="icon"> is fetched by the
        # browser over HTTP, and the preloaded data/ only exists inside the
        # module's virtual filesystem, which the browser cannot see. So the tag
        # resolved to nothing and every session logged a 404 for it.
        #
        # packaging/web/favicon.png rather than data/Icon/icon.png, which is
        # 1024x1024 and 663 KB -- the app icon, sized for a dock. Shipping that
        # as a tab icon means every visitor downloads it to draw sixteen pixels.
        # The packaged one is 128x128 and 20 KB; regenerate it from the app icon
        # with tools/generate_web_favicon.py if the icon ever changes.
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${CMAKE_SOURCE_DIR}/packaging/web/favicon.png"
                "$<TARGET_FILE_DIR:OpenDoctrines>/icon.png"
        # index.html, because that is the only entry point a host will look for.
        #
        # The target's own suffix makes OpenDoctrines.html, which is right for
        # opening a file directly and wrong for every host that serves a
        # directory -- itch.io in particular runs the game in an iframe and
        # requires index.html at the root of the upload. Without it the page is
        # a file listing, or a 404.
        #
        # A COPY, not a rename: the .html only references OpenDoctrines.js by
        # name, so both names work and load the same module. Keeping the
        # original means test.yml's package check and anything else looking for
        # OpenDoctrines.html go on working.
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "$<TARGET_FILE:OpenDoctrines>"
                "$<TARGET_FILE_DIR:OpenDoctrines>/index.html"
        COMMENT "Copying streamable music, the favicon and index.html next to the page"
        VERBATIM)
else()
    find_package(Threads REQUIRED)
    target_link_libraries(OpenDoctrines Threads::Threads)
endif()

# ── THE PS VITA: AN EBOOT, NOT AN EXECUTABLE ──
#
# What runs on a Vita is eboot.bin, a signed-for-homebrew SELF made from the
# linked ELF by VitaSDK's vita-elf-create and vita-make-fself (vita.cmake's
# vita_create_self). tools/vita_vpk.py then puts it in a .vpk with the data
# and the LiveArea, which is what a player installs (VitaShell).
#
# src/platform/vita-include holds stand-ins for the few POSIX headers newlib
# on the Vita does not have (dlfcn.h, sys/mman.h, ifaddrs.h, net/if.h,
# sys/un.h). Everything that includes them is a desktop feature -- Steam,
# the dev link, LAN addresses, Discord's local socket -- and each one already
# copes with the call failing, which is all the stand-ins do.
if(VITA)
    include("${VITASDK}/share/vita.cmake" REQUIRED)
    target_sources(OpenDoctrines PRIVATE src/platform/Vita.cpp src/platform/newlib_posix_stubs.cpp)
    target_include_directories(OpenDoctrines BEFORE PRIVATE src/platform/vita-include)
    target_link_libraries(OpenDoctrines ScePower_stub SceSysmodule_stub SceNet_stub SceNetCtl_stub)
    # VitaSDK's toolchain already links libpthread whole (its static
    # initialiser has to run), and SDL3's Threads::Threads adds -lpthread
    # again, so every pthread object is defined twice. They are the same
    # objects from the same archive: the first copy is kept.
    target_link_options(OpenDoctrines PRIVATE -Wl,--allow-multiple-definition)
    # UNSAFE: full access to the memory card and the clock settings, which is
    # what homebrew games ask for; the player sees it when installing.
    vita_create_self(eboot.bin OpenDoctrines UNSAFE)
endif()

if(APPLE)
    # IOKit for the power assertion that keeps the Mac awake during headless
    # AI training (see Game_AITrain.cpp); CoreFoundation for CFStringRef.
    target_link_libraries(OpenDoctrines "-framework IOKit" "-framework CoreFoundation")
    # Accelerate provides a vectorised BLAS. NeuralNet::forward uses it for the
    # per-layer matrix-vector product, which profiled as the single largest
    # remaining cost in self-play. Optional and macOS-only: every other platform
    # (and the Emscripten build) compiles the portable scalar loop instead, so
    # this is purely an opt-in speedup, never a build requirement.
    if(NOT EMSCRIPTEN)
        target_link_libraries(OpenDoctrines "-framework Accelerate")
        # ACCELERATE_NEW_LAPACK selects the modern (non-deprecated) CBLAS headers.
        # OD_USE_ACCELERATE is deliberately NOT defined by default.
        #
        # It routes the neural net's forward pass through Accelerate's sgemv,
        # which is mathematically identical to the scalar loop but is NOT
        # reproducible against itself at every input width: measured on
        # 2026-08-03, three identical --eval-ai runs of one model returned
        # 1.08x at 96 features and 0.83x / 1.34x / 0.87x at 104. A last-bit
        # difference flips an occasional sampled action and the games diverge
        # from there, which makes every AI measurement unrepeatable and
        # silently widens every confidence interval.
        #
        # The speedup it buys is not measurable here: a 400-turn, 2-map
        # evaluation ran 39.51s with it and 39.00s without, because the game
        # simulation dominates and the nets are a rounding error in it. A
        # reproducible benchmark is worth far more than a speedup that does not
        # show up. Define OD_USE_ACCELERATE=1 to opt back in if a net-heavy
        # workload ever proves otherwise.
        target_compile_definitions(OpenDoctrines PRIVATE ACCELERATE_NEW_LAPACK=1)
    endif()
endif()

# --- Map generator target ---
set(MAP_GEN_SOURCES
    tools/map_generator/main.cpp
    tools/map_generator/Generator.cpp
    tools/map_generator/ShapefileReader.cpp
    tools/map_generator/miniz.c
    tools/map_generator/miniz_tdef.c
    tools/map_generator/miniz_tinfl.c
    tools/map_generator/miniz_zip.c
)

add_executable(MapGenerator ${MAP_GEN_SOURCES})
target_include_directories(MapGenerator PRIVATE tools/map_generator src)
target_compile_definitions(MapGenerator PRIVATE _CRT_SECURE_NO_WARNINGS)

if(APPLE)
    target_link_libraries(MapGenerator PRIVATE "-framework CoreFoundation")
endif()

# --- hashing and signature verification ---
# Every vector is from FIPS 180-4 or RFC 8032, never from our own output: this
# is the code that decides whether a join ticket is genuine, and it is the one
# place where being wrong is both silent and total.
# --- the system file chooser ---
# Built everywhere, unconditionally: this is the code between a caller's string
# and a shell, and the platform it is wrong on is the one that has to run it.
# See tests/native_dialog_test.cpp for what a test can and cannot reach here.
add_executable(NativeDialogTest EXCLUDE_FROM_ALL
    tests/native_dialog_test.cpp
    src/util/NativeDialog.cpp
)
target_include_directories(NativeDialogTest PRIVATE src tests)

# --- the Greater Diplomacy translation layer ---
# Only exists when the layer does. It translates a shipped map on whatever
# platform is running it, which is the only check that covers Windows, Linux,
# Android and the web -- the desktop flow was only ever driven by hand on
# macOS. See tests/gdtl_test.cpp.
if(OD_GDTL_BACKEND STREQUAL "dragoman")
    add_executable(GdtlTest EXCLUDE_FROM_ALL
        tests/gdtl_test.cpp
        src/Game_Gdtl.cpp
        src/util/NativeDialog.cpp
        tools/map_generator/miniz.c
        tools/map_generator/miniz_tdef.c
        tools/map_generator/miniz_tinfl.c
        tools/map_generator/miniz_zip.c
    )
    target_include_directories(GdtlTest PRIVATE src tests tools/map_generator)
    target_link_libraries(GdtlTest ${OD_GDTL_LIBS})
    target_compile_definitions(GdtlTest PRIVATE ${OD_GDTL_DEFS}
                               OD_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    if(EMSCRIPTEN)
        # So the web build's test can RUN rather than merely link. NODERAWFS
        # gives it node's real filesystem, which is what MEMFS is standing in
        # for in a browser -- the conversion reads and writes ordinary paths
        # either way, and this is the only way to prove that on the platform
        # where nobody can click the button.
        target_link_options(GdtlTest PRIVATE
            -sNODERAWFS=1 -sALLOW_MEMORY_GROWTH=1 -sSTACK_SIZE=1048576)
    endif()
endif()

# Achievement grants against vectors from another Ed25519, and the .odstate
# rule that an archive can only OFFER grants. See tests/achievements_test.cpp.
add_executable(AchievementsTest EXCLUDE_FROM_ALL
    tests/achievements_test.cpp
    src/achievements/GrantVerify.cpp
    src/util/Ed25519.cpp
    src/OdState.cpp
    tools/map_generator/miniz.c
    tools/map_generator/miniz_tdef.c
    tools/map_generator/miniz_tinfl.c
    tools/map_generator/miniz_zip.c
)
target_include_directories(AchievementsTest PRIVATE src tests tools/map_generator)

add_executable(NetCryptoTest EXCLUDE_FROM_ALL
    tests/net_crypto_test.cpp
    src/util/Ed25519.cpp
)
target_include_directories(NetCryptoTest PRIVATE src tests)

# --- join tickets ---
# The check that used to be Cloudflare's. Almost every case is a refusal,
# because this is what a stranger passes through to be seated on a host's own
# machine. No sockets: the fixture is a real signed ticket, not a live call.
add_executable(NetTicketTest EXCLUDE_FROM_ALL
    tests/net_ticket_test.cpp
    src/net/JoinTicket.cpp
    src/net/HttpClient.cpp
    src/net/NetUrl.cpp
    src/util/Ed25519.cpp
)
target_include_directories(NetTicketTest PRIVATE src tests)

# --- seats remembered across sessions ---
# A campaign played over weeks lives or dies on returning players getting their
# own country back, so the pairing of psid to country is what this guards.
add_executable(NetHostBookTest EXCLUDE_FROM_ALL
    tests/net_hostbook_test.cpp
    src/net/HostBook.cpp
    src/net/Lobby.cpp
    src/net/HttpClient.cpp
    src/net/NetUrl.cpp
    src/net/NetProtocol.cpp
)
target_include_directories(NetHostBookTest PRIVATE src tests)

# --- tunnel address parsing ---
# Against the real shape of what these tools print, banners and all: the failure
# mode is handing players a documentation link instead of the game.
add_executable(NetTunnelTest EXCLUDE_FROM_ALL
    tests/net_tunnel_test.cpp
    src/net/Tunnel.cpp
    src/net/TorClient.cpp
    src/net/Socks5.cpp
)
target_include_directories(NetTunnelTest PRIVATE src tests)
# TorClient.cpp opens loopback sockets to find a free port and to probe Tor,
# so on Windows this target needs Winsock like NetWsServerTest does.
if(WIN32)
    target_link_libraries(NetTunnelTest ws2_32)
endif()

# --- the on-screen keyboard's layout ---
# No window: what is tested is where the keys are and what they type, which is
# the half that can be wrong without anybody noticing until a player cannot
# type an invite code. See tests/touch_keyboard_test.cpp.
add_executable(TouchKeyboardTest EXCLUDE_FROM_ALL
    tests/touch_keyboard_test.cpp
    src/TouchKeyboard.cpp
)
target_include_directories(TouchKeyboardTest PRIVATE src tests ${raylib_SOURCE_DIR}/src)
target_link_libraries(TouchKeyboardTest PRIVATE raylib)

# --- sealing turn submissions ---
# The store is a dumb bucket anyone can read and sometimes overwrite, so almost
# every case is something that must NOT open. Needs mbedTLS for AES-GCM.
add_executable(NetSealTest EXCLUDE_FROM_ALL
    tests/net_seal_test.cpp
    src/net/TurnSeal.cpp
)
target_include_directories(NetSealTest PRIVATE src tests)
target_compile_definitions(NetSealTest PRIVATE OD_ENABLE_NET=1)
if(OD_ENABLE_NET AND NOT EMSCRIPTEN)
    target_link_libraries(NetSealTest PRIVATE MbedTLS::mbedcrypto)
endif()

add_executable(LongformPasteTest EXCLUDE_FROM_ALL
    tests/longform_paste_test.cpp
    src/net/TurnStore.cpp
    src/net/TurnSeal.cpp
    # TurnStore.cpp also holds the three NETWORK-backed stores, which need an
    # HTTP client. The paste path this test exercises uses none of it -- the
    # whole point of manual mode is that it works with no infrastructure -- but
    # the translation unit is one file, so the linker wants it anyway.
    src/net/HttpClient.cpp
    src/net/NetUrl.cpp
    src/net/TlsSocket.cpp
    src/net/Socks5.cpp
    src/net/TorClient.cpp
)
target_include_directories(LongformPasteTest PRIVATE src tests)
target_compile_definitions(LongformPasteTest PRIVATE OD_ENABLE_NET=1)
find_package(Threads REQUIRED)
target_link_libraries(LongformPasteTest PRIVATE Threads::Threads)
if(OD_ENABLE_NET AND NOT EMSCRIPTEN)
    target_link_libraries(LongformPasteTest PRIVATE
        MbedTLS::mbedtls MbedTLS::mbedx509 MbedTLS::mbedcrypto)
endif()

# --- connectivity, end to end ---
# A real NetHost and a real NetSession over loopback, against a stand-in
# account service (tests/mock_issuer.mjs). This is the only test of the SEAM
# between the two halves; run it with tests/connectivity_test.sh, which brings
# the stand-in up and down around it.
add_executable(NetConnectTest EXCLUDE_FROM_ALL
    tests/net_connect_test.cpp
    src/net/Host.cpp
    src/net/Session.cpp
    src/net/NetZip.cpp
    tools/map_generator/miniz.c
    tools/map_generator/miniz_tdef.c
    tools/map_generator/miniz_tinfl.c
    src/net/RelayLink.cpp
    src/net/Lobby.cpp
    src/net/JoinTicket.cpp
    src/net/ModAttest.cpp
    src/net/NetProtocol.cpp
    src/net/NetUrl.cpp
    src/net/TurnRunner.cpp
    src/net/HttpClient.cpp
    src/net/TlsSocket.cpp
    src/net/Socks5.cpp
    src/net/TorClient.cpp
    src/net/WorldSync.cpp
    src/net/WsCommon.cpp
    src/net/WsHandshake.cpp
    src/net/WsNative.cpp
    src/net/WsServer.cpp
    src/util/Ed25519.cpp
)
target_include_directories(NetConnectTest PRIVATE src tests tools/map_generator)
target_compile_definitions(NetConnectTest PRIVATE OD_ENABLE_NET=1)
# BOTH SIDES OF THIS TEST RUN A THREAD -- NetHost and NetSession each start
# one -- and this target never said so. It linked anyway on Linux and macOS
# by accident: glibc 2.34 folded libpthread into libc, so pthread_create
# resolves with no -lpthread at all. FreeBSD keeps them separate and the link
# fails with "undefined symbol: pthread_create", which reads like a missing
# source file rather than a missing library.
find_package(Threads REQUIRED)
target_link_libraries(NetConnectTest PRIVATE Threads::Threads)
if(OD_ENABLE_NET AND NOT EMSCRIPTEN)
    target_link_libraries(NetConnectTest PRIVATE MbedTLS::mbedtls MbedTLS::mbedx509 MbedTLS::mbedcrypto)
endif()

# --- the pure rules of a long tournament ---
# Turn clock, campaign book and pending orders, seats over a long campaign,
# one-click saved servers, the lobby picker's map and search, the voice link.
add_executable(TournamentTest EXCLUDE_FROM_ALL
    tests/tournament_test.cpp
    src/net/TurnClock.cpp
    src/net/HostBook.cpp
    src/net/Lobby.cpp
    src/net/LobbyMap.cpp
    src/net/ServerBook.cpp
    src/net/HttpClient.cpp
    src/net/NetUrl.cpp
    src/net/NetProtocol.cpp
)
target_include_directories(TournamentTest PRIVATE src tests)

# --- connecting through Tor, against a stand-in SOCKS5 server ---
if(NOT WIN32 AND NOT EMSCRIPTEN)
add_executable(Socks5Test EXCLUDE_FROM_ALL
    tests/socks5_test.cpp
    src/net/Socks5.cpp
    src/net/TorClient.cpp
    src/net/TlsSocket.cpp
    src/net/WsCommon.cpp
    src/net/WsHandshake.cpp
    src/net/WsNative.cpp
    src/net/WsServer.cpp
    src/net/NetUrl.cpp
)
target_include_directories(Socks5Test PRIVATE src tests)
target_compile_definitions(Socks5Test PRIVATE OD_ENABLE_NET=1)
target_link_libraries(Socks5Test PRIVATE Threads::Threads)
if(OD_ENABLE_NET)
    target_link_libraries(Socks5Test PRIVATE MbedTLS::mbedtls MbedTLS::mbedx509 MbedTLS::mbedcrypto)
endif()
endif()

# --- the row-by-row PNG decoder against stb_image ---
add_executable(PngRowsTest EXCLUDE_FROM_ALL
    tests/png_rows_test.cpp
    src/util/PngRows.cpp
    tools/map_generator/miniz.c
    tools/map_generator/miniz_tdef.c
    tools/map_generator/miniz_tinfl.c
    tools/map_generator/miniz_zip.c
)
target_include_directories(PngRowsTest PRIVATE src tests tools/map_generator)

# --- a scripted player, for driving the real dedicated server ---
# tests/campaign_restart_test.sh runs OpenDoctrinesServer, kills it, restarts
# it, and uses this to check a returning player gets their own country, their
# orders and the turn's original deadline back. See tests/campaign_client.cpp.
add_executable(CampaignClient EXCLUDE_FROM_ALL
    tests/campaign_client.cpp
    src/net/Session.cpp
    src/net/NetZip.cpp
    tools/map_generator/miniz.c
    tools/map_generator/miniz_tdef.c
    tools/map_generator/miniz_tinfl.c
    src/net/RelayLink.cpp
    src/net/LobbyMap.cpp
    src/net/JoinTicket.cpp
    src/net/ModAttest.cpp
    src/net/NetProtocol.cpp
    src/net/NetUrl.cpp
    src/net/HttpClient.cpp
    src/net/TlsSocket.cpp
    src/net/Socks5.cpp
    src/net/TorClient.cpp
    src/net/WorldSync.cpp
    src/net/WsCommon.cpp
    src/net/WsHandshake.cpp
    src/net/WsNative.cpp
    src/util/Ed25519.cpp
)
target_include_directories(CampaignClient PRIVATE src tests tools/map_generator)
target_compile_definitions(CampaignClient PRIVATE OD_ENABLE_NET=1)
target_link_libraries(CampaignClient PRIVATE Threads::Threads)
if(OD_ENABLE_NET AND NOT EMSCRIPTEN)
    target_link_libraries(CampaignClient PRIVATE MbedTLS::mbedtls MbedTLS::mbedx509 MbedTLS::mbedcrypto)
endif()
if(WIN32)
    target_link_libraries(CampaignClient PRIVATE ws2_32)
endif()

# --- websocket server ---
# The handshake is pure string work over input that arrives on a listening port
# from strangers, so most of those cases are malformed rather than correct. The
# rest drives a real listener over loopback with a hand-built client, because
# framing bugs do not show up in string tests. No TLS: the server speaks plain
# ws:// by design (see WsServer.h), so this needs no mbedTLS.
add_executable(NetWsServerTest EXCLUDE_FROM_ALL
    tests/net_wsserver_test.cpp
    src/net/WsHandshake.cpp
    src/net/WsServer.cpp
)
target_include_directories(NetWsServerTest PRIVATE src tests)
target_compile_definitions(NetWsServerTest PRIVATE OD_ENABLE_NET=1)
if(WIN32)
    # ws2_32 explicitly. The GAME gets it transitively through mbedTLS, which
    # is why nothing noticed it was missing here -- this target links no
    # libraries at all, so on Windows every socket call in WsServer.cpp and in
    # the test's own loopback client is an unresolved symbol.
    target_link_libraries(NetWsServerTest ws2_32)
endif()

# --- lobby rules ---
# Pure logic: no sockets, no renderer, no game headers. Almost every case is a
# rule a client must not be able to break by asking nicely.
# --- lobby chat rules ---
# Pure: a number and a clock, no sockets. See src/net/ChatRules.h.
# --- announcement board ---
# Pure: parses a document, no sockets. The refusals are the point; see the
# header for why this is a sealed format.
# A window that draws the globe with a real map on it, for looking at.
# Not shipped: EXCLUDE_FROM_ALL, and nothing depends on it.
add_executable(GlobePreview EXCLUDE_FROM_ALL tools/globe_preview.cpp
               src/renderer/GlobeView.cpp src/util/Async.cpp)
target_include_directories(GlobePreview PRIVATE src)
target_link_libraries(GlobePreview raylib)

# The globe's texture mapping and its picking, held to being inverses.
#
# Links raylib for its types and raymath, and opens no window: the geometry was
# split out of GlobeView precisely so the part that has to be exact needs no GPU
# to test. A disagreement here shows up in the game as clicks landing on the
# wrong province near the poles.
# What a map says its countries did. Pure data and arithmetic: no game, no GPU.
add_executable(HistoryDoctrineTest EXCLUDE_FROM_ALL tests/history_doctrine_test.cpp
               src/map/HistoryFile.cpp)
target_include_directories(HistoryDoctrineTest PRIVATE src tests)

add_executable(GlobeProjectionTest EXCLUDE_FROM_ALL tests/globe_projection_test.cpp
               src/renderer/GlobeView.cpp src/util/Async.cpp)
target_include_directories(GlobeProjectionTest PRIVATE src tests)
target_link_libraries(GlobeProjectionTest raylib)

# The gesture layer, against a screen the test makes up.
#
# raylib's HEADERS but not raylib: the test defines the three entry points
# odTouch calls, which is the only way to hold a finger still for a frame, and
# linking the real library would collide with them.
add_executable(TouchGestureTest EXCLUDE_FROM_ALL tests/touch_gesture_test.cpp
               src/Touch.cpp)
target_include_directories(TouchGestureTest PRIVATE src tests)
target_include_directories(TouchGestureTest PRIVATE
    $<TARGET_PROPERTY:raylib,INTERFACE_INCLUDE_DIRECTORIES>)

# The same touch layer, fed by real touches through the backend the desktop
# game ships on (OD_DESKTOP_SDL): SDL's own driver-side entry points, raylib's
# SDL event loop, then odTouch. Needs a window, so CI runs it under Xvfb.
# SDL3 only: the internal touch calls it makes are SDL3's.
if(OD_DESKTOP_SDL AND OD_SDL_TARGET STREQUAL "SDL3::SDL3")
    add_executable(TouchSdlTest EXCLUDE_FROM_ALL tests/touch_sdl_test.cpp src/Touch.cpp)
    target_include_directories(TouchSdlTest PRIVATE src tests)
    target_link_libraries(TouchSdlTest PRIVATE raylib SDL3::SDL3)
    # And the same for a gamepad: a Steam Deck's controls, attached through
    # SDL's public virtual-joystick API, read by raylib and turned by odPad
    # into the cursor and clicks the game uses.
    add_executable(PadSdlTest EXCLUDE_FROM_ALL tests/pad_sdl_test.cpp src/Gamepad.cpp)
    target_include_directories(PadSdlTest PRIVATE src tests)
    target_link_libraries(PadSdlTest PRIVATE raylib SDL3::SDL3)
endif()

# Ethnic migration has to conserve people. Pure arithmetic on shares: the
# header is templated so this instantiates it on its own struct, with no raylib
# and no Game behind it.
add_executable(MinorityShareTest EXCLUDE_FROM_ALL tests/minority_share_test.cpp)
target_include_directories(MinorityShareTest PRIVATE src tests)

# Industry in state hands. Pure rules -- a ramp and the multipliers hanging off
# it -- so no world, and the property under test is that the three cannot come
# apart at any point on the ramp.
add_executable(NationalisationTest EXCLUDE_FROM_ALL tests/nationalisation_test.cpp
               src/Nationalisation.cpp)
target_include_directories(NationalisationTest PRIVATE src tests)

# Who governs, and what a legislature may do to a government compass. Pure
# rules plus the shipped party table -- no world, because the pull is
# arithmetic and the data is the other half of the risk.
add_executable(PartyRulesTest EXCLUDE_FROM_ALL tests/party_rules_test.cpp
               src/Parties.cpp)

# What a world remembers about what it was loaded with. Pure comparison, no
# world: the risk is in what the warning SAYS, not in reading a save.
add_executable(WorldProvenanceTest EXCLUDE_FROM_ALL
               tests/world_provenance_test.cpp src/WorldProvenance.cpp)
target_include_directories(WorldProvenanceTest PRIVATE src tests)

# Core.Protected's bookkeeping. The property under test is that reading the log
# cannot change it -- that is what makes the debug console undetectable to a
# mod -- so it needs no wasm runtime and no world.
add_executable(ModProtectedTest EXCLUDE_FROM_ALL
               tests/mod_protected_test.cpp src/mods/ModProtected.cpp)
target_include_directories(ModProtectedTest PRIVATE src tests)

# Fields a mod adds to a country. The two properties that carry the design --
# uninstalling a mod does not destroy its data, and one mod cannot reach
# another's -- are both properties of the store, so no world is needed.
add_executable(CountryFieldsTest EXCLUDE_FROM_ALL
               tests/country_fields_test.cpp src/CountryFields.cpp)
target_include_directories(CountryFieldsTest PRIVATE src tests)

# Commands a mod adds to the map script language. The property under test is
# that a mod can EXTEND the language and never redefine it -- a registered
# command runs on every map's scripts, including maps that never asked.
add_executable(ScriptCommandsTest EXCLUDE_FROM_ALL
               tests/script_commands_test.cpp src/ScriptCommands.cpp)
target_include_directories(ScriptCommandsTest PRIVATE src tests)

# What a mod may draw on the map. The property under test is that a fading
# effect -- paint, then paint transparent, every frame -- cannot grow the list,
# because the game walks it inside a frame.
add_executable(ModRenderLayerTest EXCLUDE_FROM_ALL
               tests/mod_render_layer_test.cpp src/ModRenderLayer.cpp)
target_include_directories(ModRenderLayerTest PRIVATE src tests)

# Screen effects a mod may ask for. The property under test is NOT the colour:
# it is that no sequence of calls produces a strobe, because that is the one
# failure here that hurts a person rather than a picture.
add_executable(ModEffectTest EXCLUDE_FROM_ALL
               tests/mod_effect_test.cpp src/ModEffectLayer.cpp)
target_include_directories(ModEffectTest PRIVATE src tests)

# Content a mod adds to the catalogues. The properties under test are that ids
# are global within a catalogue (a save records a doctrine BY ID), that AI
# visibility is opt-in, and that a persisted definition outlives its mod.
add_executable(ModContentTest EXCLUDE_FROM_ALL
               tests/mod_content_test.cpp src/ModContent.cpp)
target_include_directories(ModContentTest PRIVATE src tests)
target_include_directories(PartyRulesTest PRIVATE src tests
    $<TARGET_PROPERTY:raylib,INTERFACE_INCLUDE_DIRECTORIES>)

# The relay's framing. No network in it: the bytes are the whole risk, and a
# peer id read the wrong way round misdelivers a turn rather than failing.
add_executable(RelayLinkTest EXCLUDE_FROM_ALL tests/relay_link_test.cpp
               src/net/RelayLink.cpp)
target_include_directories(RelayLinkTest PRIVATE src tests)

add_executable(AnnouncementsTest EXCLUDE_FROM_ALL tests/announcements_test.cpp
               src/net/Announcements.cpp src/net/HttpClient.cpp
               src/net/TlsSocket.cpp src/net/Socks5.cpp src/net/TorClient.cpp src/net/NetUrl.cpp)
target_include_directories(AnnouncementsTest PRIVATE src tests)
if(OD_ENABLE_NET AND NOT EMSCRIPTEN)
    target_compile_definitions(AnnouncementsTest PRIVATE OD_ENABLE_NET=1)
    target_link_libraries(AnnouncementsTest PRIVATE
                          MbedTLS::mbedtls MbedTLS::mbedx509 MbedTLS::mbedcrypto)
endif()

# --- looking for a game ---
# The board's rules, as a parser. No socket: a listing is a string, and every
# refusal it makes is testable without a service to refuse it.
# --- the mod directory, as the game reads it ---
# A listing is a stranger's text carrying a URL a button will open, so the
# parser is tested the same way the board's is.
add_executable(ModDirTest EXCLUDE_FROM_ALL tests/mod_dir_test.cpp
               src/net/ModDir.cpp src/net/Announcements.cpp src/net/HttpClient.cpp
               src/net/TlsSocket.cpp src/net/Socks5.cpp src/net/TorClient.cpp src/net/NetUrl.cpp)
target_include_directories(ModDirTest PRIVATE src tests)
if(OD_ENABLE_NET AND NOT EMSCRIPTEN)
    target_compile_definitions(ModDirTest PRIVATE OD_ENABLE_NET=1)
    target_link_libraries(ModDirTest PRIVATE
                          MbedTLS::mbedtls MbedTLS::mbedx509 MbedTLS::mbedcrypto)
endif()

add_executable(LfgTest EXCLUDE_FROM_ALL tests/lfg_test.cpp
               src/net/Lfg.cpp src/net/HostAddress.cpp src/net/Announcements.cpp
               src/net/HttpClient.cpp src/net/TlsSocket.cpp src/net/Socks5.cpp src/net/TorClient.cpp src/net/NetUrl.cpp)
target_include_directories(LfgTest PRIVATE src tests)
if(OD_ENABLE_NET AND NOT EMSCRIPTEN)
    target_compile_definitions(LfgTest PRIVATE OD_ENABLE_NET=1)
    target_link_libraries(LfgTest PRIVATE
                          MbedTLS::mbedtls MbedTLS::mbedx509 MbedTLS::mbedcrypto)
endif()

# --- stream-safe redaction ---
# Pure string work: what a code and a path look like on camera.
# --- chat votes ---
# Chat plays the country. Pure counting: no socket, no game state.
# --- twitch chat lines ---
# --- obs overlay feed ---
# --- stream join links ---
# --- discord presence text ---
add_executable(PresenceTest EXCLUDE_FROM_ALL tests/presence_test.cpp
               src/stream/Presence.cpp src/stream/DiscordRpc.cpp)
target_include_directories(PresenceTest PRIVATE src tests)

add_executable(JoinLinkTest EXCLUDE_FROM_ALL tests/join_link_test.cpp
               src/stream/JoinLink.cpp src/net/HostAddress.cpp)
target_include_directories(JoinLinkTest PRIVATE src tests)

add_executable(OverlayFeedTest EXCLUDE_FROM_ALL tests/overlay_feed_test.cpp
               src/stream/OverlayFeed.cpp src/StreamSafe.cpp)
target_include_directories(OverlayFeedTest PRIVATE src tests)

add_executable(IrcParseTest EXCLUDE_FROM_ALL tests/irc_parse_test.cpp
               src/stream/IrcParse.cpp)
target_include_directories(IrcParseTest PRIVATE src tests)

add_executable(ChatVoteTest EXCLUDE_FROM_ALL tests/chat_vote_test.cpp
               src/stream/ChatVote.cpp)
target_include_directories(ChatVoteTest PRIVATE src tests)

add_executable(StreamSafeTest EXCLUDE_FROM_ALL tests/stream_safe_test.cpp
               src/StreamSafe.cpp)
target_include_directories(StreamSafeTest PRIVATE src tests)

# What "Show Actual Flags" turns off, for the flags the game DESIGNS. Links
# FlagGen only -- FlagColor.h is header-only and FlagGen calls nothing in
# FlagRenderer -- so this needs no window and no map. See docs/flag-censoring.md.
# A build for a market that prohibits the symbols the flag generator can draw
# (Germany, Austria). Starts with censoring ON whatever the machine's locale
# says, because a player in Germany on an English-locale machine is still a
# player in Germany. The player can still turn it back on in Settings; this is
# a default, not a lock. See CENSOR.md.
option(OD_CENSOR_FLAGS_BY_DEFAULT "Ship with flag censoring on by default (regional build)" OFF)
if(OD_CENSOR_FLAGS_BY_DEFAULT)
    add_compile_definitions(OD_CENSOR_FLAGS_BY_DEFAULT)
    message(STATUS "Flag censoring is ON by default in this build (regional)")
endif()

add_executable(FlagCensorTest EXCLUDE_FROM_ALL
    tests/flag_censor_test.cpp
    src/flag/FlagGen.cpp)
target_include_directories(FlagCensorTest PRIVATE src src/renderer tools/map_generator)
target_link_libraries(FlagCensorTest raylib)

add_executable(NetChatTest EXCLUDE_FROM_ALL tests/net_chat_test.cpp)
target_include_directories(NetChatTest PRIVATE src tests)

add_executable(NetLobbyTest EXCLUDE_FROM_ALL
    tests/net_lobby_test.cpp
    src/net/Lobby.cpp
    src/net/NetProtocol.cpp
    src/net/TurnRunner.cpp
)
target_include_directories(NetLobbyTest PRIVATE src tests)

# --- account client ---
# The pure halves: the JSON reader that parses replies from the network, and
# the local nickname check. No sockets, so no OD_ENABLE_NET and no mbedTLS.
add_executable(NetAccountTest EXCLUDE_FROM_ALL
    tests/net_account_test.cpp
    src/net/AccountClient.cpp
    src/net/BadgeStyle.cpp
    src/net/HttpClient.cpp
    src/net/NetUrl.cpp
    src/net/ServerBook.cpp
    src/net/TurnStore.cpp
    src/net/TurnStoreRunner.cpp
    # AccountClient puts its status messages through T() (cca1a1f), so this
    # target needs the translation table, as ModManagerTest and LocaleTest do.
    # Without it the link fails on od::i18n::tr and the suite never runs.
    src/i18n/Locale.cpp
    src/i18n/Normalize.cpp
    src/i18n/Arabic.cpp
)
target_include_directories(NetAccountTest PRIVATE src tests)
find_package(Threads REQUIRED)
# odseal because src/i18n/Normalize.cpp includes it -- the same reason
# LocaleTest links it.
target_link_libraries(NetAccountTest Threads::Threads odseal)

# --- multiplayer wire format ---
# Pure bytes in, bytes out: no raylib, no game headers, no sockets. This is the
# layer that parses input from strangers, so most of the test is about what it
# refuses rather than what it round-trips.
add_executable(NetProtocolTest EXCLUDE_FROM_ALL
    tests/net_protocol_test.cpp
    src/net/NetProtocol.cpp
    src/net/WorldSync.cpp
    src/net/NetUrl.cpp
    src/util/Ed25519.cpp
    src/net/WsCommon.cpp
    src/net/WsUnavailable.cpp
)
target_include_directories(NetProtocolTest PRIVATE src tests)

# --- mod sides and attestation ---
# Pure logic: no archives, no runtime, no network. What a mod's declared side
# means for its grants, and what the two ends of a join tell each other.
add_executable(NetAttestTest EXCLUDE_FROM_ALL
    tests/net_attest_test.cpp
    src/net/ModAttest.cpp
    src/mods/ModPackage.cpp
    tools/map_generator/miniz.c
    tools/map_generator/miniz_tdef.c
    tools/map_generator/miniz_tinfl.c
    tools/map_generator/miniz_zip.c
)
target_include_directories(NetAttestTest PRIVATE src tests tools/map_generator)

# --- .odmod reader tests ---
# Fixture-driven; builds hostile archives at runtime rather than committing
# them. Not built by default -- `cmake --build . --target ModArchiveTest`.
add_executable(ModArchiveTest EXCLUDE_FROM_ALL
    tests/mod_archive_test.cpp
    src/mods/ModPackage.cpp
    src/net/ModAttest.cpp
    tools/map_generator/miniz.c
    tools/map_generator/miniz_tdef.c
    tools/map_generator/miniz_tinfl.c
    tools/map_generator/miniz_zip.c
)
target_include_directories(ModArchiveTest PRIVATE src tests tools/map_generator)

# Drives a real compiled .wasm through the runtime: capability enforcement,
# fuel exhaustion, memory limits, UI panel ownership. Needs the fixture modules
# from tests/build_test_mods.sh; skips those cases loudly if they are absent.
add_executable(ModRuntimeTest EXCLUDE_FROM_ALL
    tests/mod_runtime_test.cpp
    src/mods/ModPackage.cpp
    src/net/ModAttest.cpp
    src/mods/ModRuntime.cpp
    src/mods/ModHost.cpp
    src/mods/ModProtected.cpp
    tools/map_generator/miniz.c
    tools/map_generator/miniz_tdef.c
    tools/map_generator/miniz_tinfl.c
    tools/map_generator/miniz_zip.c
)
target_include_directories(ModRuntimeTest PRIVATE src tests tools/map_generator)
if(OD_MODS_BACKEND STREQUAL "wamr")
    target_link_libraries(ModRuntimeTest vmlib)
    target_compile_definitions(ModRuntimeTest PRIVATE OD_MODS_WAMR=1)
endif()

# EVERY CAPABILITY, CALLED. ModAbiTest proves the host's table matches
# abi.json, and gen_bindings.py/check_bindings.py prove every SDK binding
# describes it -- none of which calls anything. This loads one generated mod
# per gearbox module, each invoking every import in that module, and checks
# the host answered all of them. See tools/gen_capability_mods.py.
add_executable(ModCapabilityTest EXCLUDE_FROM_ALL
    tests/mod_capability_test.cpp
    src/mods/ModPackage.cpp
    src/net/ModAttest.cpp
    src/mods/ModRuntime.cpp
    src/mods/ModHost.cpp
    src/mods/ModProtected.cpp
    tools/map_generator/miniz.c
    tools/map_generator/miniz_tdef.c
    tools/map_generator/miniz_tinfl.c
    tools/map_generator/miniz_zip.c
)
target_include_directories(ModCapabilityTest PRIVATE src tests tools/map_generator)
if(OD_MODS_BACKEND STREQUAL "wamr")
    target_link_libraries(ModCapabilityTest vmlib)
    target_compile_definitions(ModCapabilityTest PRIVATE OD_MODS_WAMR=1)
endif()

# Exercises the state machine, grants and persistence against a scratch mods
# directory, using the same import/scan path the mod menu uses.
add_executable(ModManagerTest EXCLUDE_FROM_ALL
    tests/mod_manager_test.cpp
    src/mods/ModPackage.cpp
    src/net/ModAttest.cpp
    src/mods/ModRuntime.cpp
    src/mods/ModHost.cpp
    src/mods/ModProtected.cpp
    src/mods/ModManager.cpp
    src/mods/ModUpdates.cpp
    # ModManager::modStateName puts the four mod states through T(), so this
    # target needs the translation table like LocaleTest does. Without it the
    # link fails on od::i18n::tr with nothing to say which string wanted it.
    src/i18n/Locale.cpp
    src/i18n/Normalize.cpp
    src/i18n/Arabic.cpp
    tools/map_generator/miniz.c
    tools/map_generator/miniz_tdef.c
    tools/map_generator/miniz_tinfl.c
    tools/map_generator/miniz_zip.c
)
target_include_directories(ModManagerTest PRIVATE src tests tools/map_generator)
# Normalize.cpp includes odseal.h, and the library carries its own include path
# as PUBLIC -- so linking it is what makes the header resolvable. Same reason
# LocaleTest links it.
target_link_libraries(ModManagerTest odseal)

# The in-game updater: the version comparison (which must agree with
# tools/odver.py), the hostile-input parsing of a release reply, and the rule
# that installing an update never deletes anything.
# GifEncoder is raylib-free by design (cstdint/cstdio/string/vector only), so
# the timelapse writer can be tested on its own. tests/gif_encoder_check.py then
# decodes what it wrote with Pillow -- an encoder cannot verify its own LZW.
add_executable(GifEncoderTest EXCLUDE_FROM_ALL
    tests/gif_encoder_test.cpp
    src/GifEncoder.cpp)
target_include_directories(GifEncoderTest PRIVATE src)

# The indexed-PNG writer the .odmap layers go through. Raylib-free like the GIF
# encoder above, and for the same reason: it is a bitstream writer, so it has to
# be testable without a window or a map. tests/png_write_check.py then re-reads
# what it wrote with Pillow, since an encoder cannot verify its own deflate.
# What the host does with bytes a stranger chose. Links exactly like the
# dedicated server -- the same simulation, the same no-GL raylib -- because
# testing order intake means loading a real map, and a test that needed a window
# could not run anywhere this matters.
if(NOT EMSCRIPTEN AND NOT ANDROID)
    set(ORDER_TEST_SOURCES ${GAME_SOURCES})
    list(REMOVE_ITEM ORDER_TEST_SOURCES main.cpp)
    list(APPEND ORDER_TEST_SOURCES
        tests/order_validation_test.cpp
        src/server/ServerRaylib.cpp
        src/server/ServerRaylibStubs.cpp)
    add_executable(OrderValidationTest EXCLUDE_FROM_ALL ${ORDER_TEST_SOURCES})
    # Built from GAME_SOURCES; see the note at that list.
    target_link_libraries(OrderValidationTest odseal)
    target_compile_definitions(OrderValidationTest PRIVATE OD_SERVER=1
                               OD_ACCOUNT_ISSUER="${OD_ACCOUNT_ISSUER}")
    target_include_directories(OrderValidationTest PRIVATE src tools/map_generator
        $<TARGET_PROPERTY:raylib,INTERFACE_INCLUDE_DIRECTORIES>)
    if(OD_NET_BACKEND STREQUAL "mbedtls")
        target_link_libraries(OrderValidationTest
                              MbedTLS::mbedtls MbedTLS::mbedx509 MbedTLS::mbedcrypto)
        target_compile_definitions(OrderValidationTest PRIVATE OD_ENABLE_NET=1)
    endif()
    if(OD_P2P_DEFS)
        target_link_libraries(OrderValidationTest ${OD_P2P_LIBS})
        target_compile_definitions(OrderValidationTest PRIVATE ${OD_P2P_DEFS})
    endif()
    if(WIN32)
        target_link_libraries(OrderValidationTest ws2_32 comdlg32)
    endif()
    if(UNIX AND NOT APPLE)
        find_package(Threads REQUIRED)
        target_link_libraries(OrderValidationTest Threads::Threads)
    endif()
    if(APPLE)
        target_link_libraries(OrderValidationTest
                              "-framework IOKit" "-framework CoreFoundation")
    endif()

    # Each troop kind's own rule, set up directly on the 1914 map: the shipped
    # AI fields too few of the kinds for play to show the rules work.
    set(TROOP_TEST_SOURCES ${GAME_SOURCES})
    list(REMOVE_ITEM TROOP_TEST_SOURCES main.cpp)
    list(APPEND TROOP_TEST_SOURCES
        tests/troop_rules_test.cpp
        src/server/ServerRaylib.cpp
        src/server/ServerRaylibStubs.cpp)
    add_executable(TroopRulesTest EXCLUDE_FROM_ALL ${TROOP_TEST_SOURCES})
    # Built from GAME_SOURCES; see the note at that list.
    target_link_libraries(TroopRulesTest odseal)
    target_compile_definitions(TroopRulesTest PRIVATE OD_SERVER=1
                               OD_ACCOUNT_ISSUER="${OD_ACCOUNT_ISSUER}")
    target_include_directories(TroopRulesTest PRIVATE src tools/map_generator
        $<TARGET_PROPERTY:raylib,INTERFACE_INCLUDE_DIRECTORIES>)
    if(OD_NET_BACKEND STREQUAL "mbedtls")
        target_link_libraries(TroopRulesTest
                              MbedTLS::mbedtls MbedTLS::mbedx509 MbedTLS::mbedcrypto)
        target_compile_definitions(TroopRulesTest PRIVATE OD_ENABLE_NET=1)
    endif()
    if(OD_P2P_DEFS)
        target_link_libraries(TroopRulesTest ${OD_P2P_LIBS})
        target_compile_definitions(TroopRulesTest PRIVATE ${OD_P2P_DEFS})
    endif()
    if(WIN32)
        target_link_libraries(TroopRulesTest ws2_32 comdlg32)
    endif()
    if(UNIX AND NOT APPLE)
        target_link_libraries(TroopRulesTest Threads::Threads)
    endif()
    if(APPLE)
        target_link_libraries(TroopRulesTest
                              "-framework IOKit" "-framework CoreFoundation")
    endif()

    # Mod-API fuzzer. Same server-build world as the order test -- a real map,
    # no window -- because the surface under test is the Game::mod* ABI the mod
    # host forwards to, and the fuzzer drives it with hostile input.
    set(MOD_FUZZ_SOURCES ${GAME_SOURCES})
    list(REMOVE_ITEM MOD_FUZZ_SOURCES main.cpp)
    list(APPEND MOD_FUZZ_SOURCES
        tests/mod_api_fuzz_test.cpp
        src/server/ServerRaylib.cpp
        src/server/ServerRaylibStubs.cpp)
    add_executable(ModApiFuzzTest EXCLUDE_FROM_ALL ${MOD_FUZZ_SOURCES})
    target_link_libraries(ModApiFuzzTest odseal)
    target_compile_definitions(ModApiFuzzTest PRIVATE OD_SERVER=1
                               OD_ACCOUNT_ISSUER="${OD_ACCOUNT_ISSUER}")
    target_include_directories(ModApiFuzzTest PRIVATE src tools/map_generator
        $<TARGET_PROPERTY:raylib,INTERFACE_INCLUDE_DIRECTORIES>)
    if(OD_NET_BACKEND STREQUAL "mbedtls")
        target_link_libraries(ModApiFuzzTest
                              MbedTLS::mbedtls MbedTLS::mbedx509 MbedTLS::mbedcrypto)
        target_compile_definitions(ModApiFuzzTest PRIVATE OD_ENABLE_NET=1)
    endif()
    if(OD_P2P_DEFS)
        target_link_libraries(ModApiFuzzTest ${OD_P2P_LIBS})
        target_compile_definitions(ModApiFuzzTest PRIVATE ${OD_P2P_DEFS})
    endif()
    if(WIN32)
        target_link_libraries(ModApiFuzzTest ws2_32 comdlg32)
    endif()
    if(UNIX AND NOT APPLE)
        find_package(Threads REQUIRED)
        target_link_libraries(ModApiFuzzTest Threads::Threads)
    endif()
    if(APPLE)
        target_link_libraries(ModApiFuzzTest
                              "-framework IOKit" "-framework CoreFoundation")
    endif()

    # Doctrine conflict rules. Same server-build world as the order test -- a
    # real map, no window -- because the rule under test lives in Game and the
    # thing worth checking is what enactPolicy does, not what a screen draws.
    set(POLICY_TEST_SOURCES ${GAME_SOURCES})
    list(REMOVE_ITEM POLICY_TEST_SOURCES main.cpp)
    list(APPEND POLICY_TEST_SOURCES
        tests/policy_rules_test.cpp
        src/server/ServerRaylib.cpp
        src/server/ServerRaylibStubs.cpp)
    add_executable(PolicyRulesTest EXCLUDE_FROM_ALL ${POLICY_TEST_SOURCES})
    # Built from GAME_SOURCES; see the note at that list.
    target_link_libraries(PolicyRulesTest odseal)
    target_compile_definitions(PolicyRulesTest PRIVATE OD_SERVER=1
                               OD_ACCOUNT_ISSUER="${OD_ACCOUNT_ISSUER}")
    target_include_directories(PolicyRulesTest PRIVATE src tools/map_generator
        $<TARGET_PROPERTY:raylib,INTERFACE_INCLUDE_DIRECTORIES>)
    if(OD_NET_BACKEND STREQUAL "mbedtls")
        target_link_libraries(PolicyRulesTest
                              MbedTLS::mbedtls MbedTLS::mbedx509 MbedTLS::mbedcrypto)
        target_compile_definitions(PolicyRulesTest PRIVATE OD_ENABLE_NET=1)
    endif()

    # Fog of war in multiplayer: what one seat is sent, host world to client
    # world in one process. Same server-build world as the doctrine test.
    set(FOG_NET_TEST_SOURCES ${GAME_SOURCES})
    list(REMOVE_ITEM FOG_NET_TEST_SOURCES main.cpp)
    list(APPEND FOG_NET_TEST_SOURCES
        tests/fog_net_test.cpp
        src/server/ServerRaylib.cpp
        src/server/ServerRaylibStubs.cpp)
    add_executable(FogNetTest EXCLUDE_FROM_ALL ${FOG_NET_TEST_SOURCES})
    # Built from GAME_SOURCES; see the note at that list.
    target_link_libraries(FogNetTest odseal)
    target_compile_definitions(FogNetTest PRIVATE OD_SERVER=1
                               OD_ACCOUNT_ISSUER="${OD_ACCOUNT_ISSUER}")
    target_include_directories(FogNetTest PRIVATE src tools/map_generator
        $<TARGET_PROPERTY:raylib,INTERFACE_INCLUDE_DIRECTORIES>)
    if(OD_NET_BACKEND STREQUAL "mbedtls")
        target_link_libraries(FogNetTest
                              MbedTLS::mbedtls MbedTLS::mbedx509 MbedTLS::mbedcrypto)
        target_compile_definitions(FogNetTest PRIVATE OD_ENABLE_NET=1)
    endif()
    if(OD_P2P_DEFS)
        target_link_libraries(FogNetTest ${OD_P2P_LIBS})
        target_compile_definitions(FogNetTest PRIVATE ${OD_P2P_DEFS})
    endif()
    if(WIN32)
        target_link_libraries(FogNetTest ws2_32 comdlg32)
    endif()
    if(UNIX AND NOT APPLE)
        find_package(Threads REQUIRED)
        target_link_libraries(FogNetTest Threads::Threads)
    endif()
    if(APPLE)
        target_link_libraries(FogNetTest "-framework IOKit" "-framework CoreFoundation")
    endif()
    if(OD_P2P_DEFS)
        target_link_libraries(PolicyRulesTest ${OD_P2P_LIBS})
        target_compile_definitions(PolicyRulesTest PRIVATE ${OD_P2P_DEFS})
    endif()
    if(WIN32)
        target_link_libraries(PolicyRulesTest ws2_32 comdlg32)
    endif()
    if(UNIX AND NOT APPLE)
        find_package(Threads REQUIRED)
        target_link_libraries(PolicyRulesTest Threads::Threads)
    endif()
    if(APPLE)
        target_link_libraries(PolicyRulesTest
                              "-framework IOKit" "-framework CoreFoundation")
    endif()
endif()

add_executable(PngWriteTest EXCLUDE_FROM_ALL
    tests/png_write_test.cpp
    src/util/PngWrite.cpp
    tools/map_generator/miniz.c
    tools/map_generator/miniz_tdef.c
    tools/map_generator/miniz_tinfl.c)
target_include_directories(PngWriteTest PRIVATE src tools/map_generator
                           ${raylib_SOURCE_DIR}/src/external)

# Flags rendered headless through the game's renderer into one contact-sheet
# PNG: tests/flag_sheet.cpp. For looking at what the generators and restyles
# actually produce, two hundred at a time.
add_executable(FlagSheet EXCLUDE_FROM_ALL
    tests/flag_sheet.cpp
    src/flag/FlagGen.cpp
    src/flag/FlagLookalike.cpp
    src/renderer/FlagRenderer.cpp
    src/renderer/NanoSVGWrapper.cpp
    src/PoliticalIdentity.cpp)
target_include_directories(FlagSheet PRIVATE src src/renderer tools/map_generator)
target_link_libraries(FlagSheet raylib)

# Rasterises two SVGs through the game's own nanosvg and compares the pixels.
# What tools/optimize_flag_svgs.py is checked with -- see the header of either
# file. Standalone on purpose: no raylib, no game, so it builds and runs
# anywhere the artwork needs re-optimising.
add_executable(SvgRenderDiff EXCLUDE_FROM_ALL
    tests/svg_render_diff.cpp
    src/renderer/NanoSVGWrapper.cpp)
target_include_directories(SvgRenderDiff PRIVATE src src/renderer tools/map_generator)

# The AI model container: deinterleave + deflate, and back again.
#
# Separate target rather than a case in NeuralNetTest, because that one is kept
# free of miniz on purpose. This needs it, and nothing else -- no raylib, no
# game, no map -- so it runs anywhere the model file needs checking.
# The map-script expression language. Links only Expr.cpp and ScriptValue.cpp
# -- not ScriptEngine.cpp, and so not Game.h or raylib. That is the point of
# the split: `2 + 3 * 4` is testable without a window.
add_executable(ScriptExprTest EXCLUDE_FROM_ALL
    tests/script_expr_test.cpp
    src/script/Expr.cpp
    src/script/Blocks.cpp
    src/script/ScriptValue.cpp)
target_include_directories(ScriptExprTest PRIVATE src)

# --- the foreign-dialect translators ---
# Links Dialects.cpp alone: no ScriptEngine, no Game, no raylib. A dialect
# translates foreign script text into native script text and never executes
# anything, so its whole behaviour is testable without a world. If this target
# ever needs one, a dialect has grown an evaluator of its own.
add_executable(ScriptDialectTest EXCLUDE_FROM_ALL
    tests/script_dialect_test.cpp
    src/script/Dialects.cpp
    src/script/ScriptValue.cpp)
target_include_directories(ScriptDialectTest PRIVATE src)

# --- the monument catalogue and its arithmetic ---
# Pure: no Game, no map, no window. The half that needs a world is tested with
# the game layer. See src/Monuments.h.
# High contrast's colour transform (src/Theme.h) against the promises it makes:
# idempotent, 21:1 / 7:1 contrast, hues kept, off is off. Header-only, so this
# is the whole of it.
add_executable(ThemeTest EXCLUDE_FROM_ALL tests/theme_test.cpp)
target_include_directories(ThemeTest PRIVATE src)
target_link_libraries(ThemeTest PRIVATE raylib)

# The calendar/era conversions (BC/AD, AUC, sexagenary, Kōki, Juche, Anno Mundi,
# Holocene). Links only src/DateSystems.cpp -- the arithmetic is dependency-free
# so the anchors (1 AD == 辛酉, 753 BC == 1 AUC, the no-year-zero boundary) are
# pinned without a window or a map.
add_executable(DateSystemsTest EXCLUDE_FROM_ALL
    tests/date_systems_test.cpp
    src/DateSystems.cpp)
target_include_directories(DateSystemsTest PRIVATE src)

# The sector tax book (src/SpecTaxBook.h), header-only, without a Game.
add_executable(SpecTaxBookTest EXCLUDE_FROM_ALL tests/spec_tax_book_test.cpp)
target_include_directories(SpecTaxBookTest PRIVATE src)

add_executable(MonumentsTest EXCLUDE_FROM_ALL
    tests/monuments_test.cpp
    src/Monuments.cpp
)
target_include_directories(MonumentsTest PRIVATE src tests)

# Fog of war: visibility, sharing, memory and the save codec (src/Fog.h).
add_executable(FogTest EXCLUDE_FROM_ALL
    tests/fog_test.cpp
    src/Fog.cpp
)
target_include_directories(FogTest PRIVATE src tests)

# --- the parsers, fed input nobody would write on purpose ---
# The three places the game reads bytes it did not write: a multiplayer socket,
# a map script, and a mod off the internet. tools/fuzz.py plays whole games;
# this one breaks input on purpose. See the file's header.
add_executable(FuzzParsersTest EXCLUDE_FROM_ALL
    tests/fuzz_parsers_test.cpp
    src/net/NetProtocol.cpp
    src/net/WorldSync.cpp
    src/net/NetUrl.cpp
    src/net/WsCommon.cpp
    src/net/WsUnavailable.cpp
    src/util/Ed25519.cpp
    src/script/Expr.cpp
    src/script/Blocks.cpp
    src/script/ScriptValue.cpp
    src/mods/ModPackage.cpp
    src/net/ModAttest.cpp
    tools/map_generator/miniz.c
    tools/map_generator/miniz_tdef.c
    tools/map_generator/miniz_tinfl.c
    tools/map_generator/miniz_zip.c
)
target_include_directories(FuzzParsersTest PRIVATE src tests tools/map_generator)

add_executable(ModelBlobTest EXCLUDE_FROM_ALL
    tests/model_blob_test.cpp
    src/ai/ModelBlob.cpp
    tools/map_generator/miniz.c
    tools/map_generator/miniz_tdef.c
    tools/map_generator/miniz_tinfl.c)
target_include_directories(ModelBlobTest PRIVATE src tools/map_generator)

# Converts a model between the plain and the compressed container. Links the
# game's own ModelBlob.cpp: a packer with its own copy of the format would
# eventually write files only it could read. See tools/model_pack.cpp.
add_executable(ModelPack EXCLUDE_FROM_ALL
    tools/model_pack.cpp
    src/ai/ModelBlob.cpp
    tools/map_generator/miniz.c
    tools/map_generator/miniz_tdef.c
    tools/map_generator/miniz_tinfl.c)
target_include_directories(ModelPack PRIVATE src tools/map_generator)

# Finite-difference gradient checks for the AI's hand-written backward passes.
# Deliberately links only NeuralNet.cpp: these must stay runnable without a
# window, a map or a model.
add_executable(NeuralNetTest EXCLUDE_FROM_ALL
    tests/neural_net_test.cpp
    src/ai/NeuralNet.cpp)
target_include_directories(NeuralNetTest PRIVATE src)

# sim::Order's byte encoding, round-tripped for every kind. Links only the
# codec (src/sim/Order.cpp), never Game: the encoding must be testable without
# a world. raylib's headers because Order.h carries the real Pending* structs
# from GameStructs.h -- see BattleRulesTest for why not a copy of them.
add_executable(OrderCodecTest EXCLUDE_FROM_ALL
    tests/order_codec_test.cpp
    src/sim/Order.cpp)
target_include_directories(OrderCodecTest PRIVATE src
    $<TARGET_PROPERTY:raylib,INTERFACE_INCLUDE_DIRECTORIES>)

# --- the communication window ---
# The dialogue speaker, drawn as a video link rather than as a character: a
# small luminance buffer put through a filter that colours it from the
# player's accent. Art here is authored in grey exactly once -- the palette
# is the shader's job, not the artist's. Needs raylib for the render texture
# and the shader, but never opens a window of its own.
add_executable(TransmissionPreview EXCLUDE_FROM_ALL
    tools/transmission_preview.cpp
    src/comms/Transmission.cpp)
target_include_directories(TransmissionPreview PRIVATE src)
target_link_libraries(TransmissionPreview raylib)
if(APPLE)
    target_link_libraries(TransmissionPreview "-framework IOKit" "-framework CoreFoundation")
endif()

# --- dialogue: the textbox markup ---
# Pure text handling -- no raylib, no window -- so the parser and the line
# breaker are checked on every platform's CI. See tests/dialog_test.cpp.
add_executable(DialogTest EXCLUDE_FROM_ALL
    tests/dialog_test.cpp
    src/dialog/DialogScript.cpp)
target_include_directories(DialogTest PRIVATE src)

# --- the language layer ---
# Lookup, fallback and the transliteration of invented names. No raylib and no
# window: this is string handling, and it is checked on every platform's CI for
# the same reason the dialogue parser is.
# --- odseal: the contract, both halves ---
# A prebuilt that links but misbehaves is worse than one that is missing. This
# asserts the two coverages that must be refused are refused, and that the ones
# sharing a script with them still pass. See docs/odseal.md.
add_executable(OdsealTest EXCLUDE_FROM_ALL tests/odseal_test.cpp)
target_link_libraries(OdsealTest odseal)

# --- Where a factory may stand ---
# industryCapacity() is a header-only rule read by the province panel, the AI,
# the turn resolver and the multiplayer host, and its constants are a balance
# change to every shipped map at once. Header-only, so this links NOTHING: no
# window, no map, no game. See tests/industry_capacity_test.cpp.
add_executable(IndustryCapacityTest EXCLUDE_FROM_ALL tests/industry_capacity_test.cpp)
target_include_directories(IndustryCapacityTest PRIVATE src)

# --- Dividing a garrison ---
# The shares a set of move orders takes out of one province have to add up to
# the province. They did not: each order rounded down on its own, so an odd
# garrison split in two stranded a man. Pure integer arithmetic, links nothing.
# See tests/army_split_test.cpp.
add_executable(DistrictRulesTest EXCLUDE_FROM_ALL tests/district_rules_test.cpp)
add_executable(CountryProfileTest EXCLUDE_FROM_ALL tests/country_profile_test.cpp)
add_executable(FeedbackClientTest EXCLUDE_FROM_ALL tests/feedback_client_test.cpp)
add_executable(MailRulesTest EXCLUDE_FROM_ALL tests/mail_rules_test.cpp src/Mail.cpp)
add_executable(ToolReleaseTest EXCLUDE_FROM_ALL tests/tool_release_test.cpp
               src/net/ToolRelease.cpp src/net/HttpClient.cpp src/net/TlsSocket.cpp src/net/Socks5.cpp src/net/TorClient.cpp
               src/net/NetUrl.cpp)
target_include_directories(ToolReleaseTest PRIVATE src src/net)
target_compile_definitions(ToolReleaseTest PRIVATE OD_ENABLE_NET=1)
# mbedTLS is not built for the browser; these are host-side tests that need
# real sockets, so on web they simply are not linked. Same guard as
# NetConnectTest above.
if(OD_ENABLE_NET AND NOT EMSCRIPTEN)
    target_link_libraries(ToolReleaseTest PRIVATE
                          MbedTLS::mbedtls MbedTLS::mbedx509 MbedTLS::mbedcrypto)
endif()

add_executable(LlmRoundTripTest EXCLUDE_FROM_ALL tests/llm_roundtrip_test.cpp
               src/llm/Advisor.cpp src/Mail.cpp
               src/net/HttpClient.cpp src/net/TlsSocket.cpp src/net/Socks5.cpp src/net/TorClient.cpp src/net/NetUrl.cpp)
target_include_directories(LlmRoundTripTest PRIVATE src src/llm)
target_compile_definitions(LlmRoundTripTest PRIVATE OD_ENABLE_NET=1)
# mbedTLS is not built for the browser; these are host-side tests that need
# real sockets, so on web they simply are not linked. Same guard as
# NetConnectTest above.
if(OD_ENABLE_NET AND NOT EMSCRIPTEN)
    target_link_libraries(LlmRoundTripTest PRIVATE
                          MbedTLS::mbedtls MbedTLS::mbedx509 MbedTLS::mbedcrypto)
endif()

add_executable(AdvisorTest EXCLUDE_FROM_ALL tests/advisor_test.cpp
               src/llm/Advisor.cpp src/llm/Runner.cpp src/Mail.cpp
               src/net/ToolRelease.cpp src/net/HttpClient.cpp src/net/TlsSocket.cpp src/net/Socks5.cpp src/net/TorClient.cpp
               src/net/NetUrl.cpp src/util/RunCurl.cpp)
target_include_directories(AdvisorTest PRIVATE src src/llm)
target_compile_definitions(AdvisorTest PRIVATE OD_ENABLE_NET=1)
# The whole of mbedTLS, not just mbedcrypto: TlsSocket needs mbedtls_net_*,
# which lives in mbedtls proper. Linking only the crypto half compiled fine and
# failed at the link, which is how this was missed the first time.
# mbedTLS is not built for the browser; these are host-side tests that need
# real sockets, so on web they simply are not linked. Same guard as
# NetConnectTest above.
if(OD_ENABLE_NET AND NOT EMSCRIPTEN)
    target_link_libraries(AdvisorTest PRIVATE
                          MbedTLS::mbedtls MbedTLS::mbedx509 MbedTLS::mbedcrypto)
endif()
target_include_directories(MailRulesTest PRIVATE src)

# Needs a running model runner, so NOT in run_all.sh: it measures the MODEL,
# not us -- whether one actually reaches for the tools that steer a country.
add_executable(LlmToolsLiveCheck EXCLUDE_FROM_ALL tests/llm_tools_live_check.cpp
               src/llm/Advisor.cpp src/Mail.cpp
               src/net/HttpClient.cpp src/net/TlsSocket.cpp src/net/Socks5.cpp src/net/TorClient.cpp src/net/NetUrl.cpp)
target_include_directories(LlmToolsLiveCheck PRIVATE src src/llm)
target_compile_definitions(LlmToolsLiveCheck PRIVATE OD_ENABLE_NET=1)
# mbedTLS is not built for the browser; these are host-side tests that need
# real sockets, so on web they simply are not linked. Same guard as
# NetConnectTest above.
if(OD_ENABLE_NET AND NOT EMSCRIPTEN)
    target_link_libraries(LlmToolsLiveCheck PRIVATE
                          MbedTLS::mbedtls MbedTLS::mbedx509 MbedTLS::mbedcrypto)
endif()

# Needs the internet, so NOT in run_all.sh. Run by hand after touching connect.
add_executable(NetLiveCheck EXCLUDE_FROM_ALL tests/net_live_check.cpp
               src/net/HttpClient.cpp src/net/TlsSocket.cpp src/net/Socks5.cpp src/net/TorClient.cpp src/net/NetUrl.cpp)
target_include_directories(NetLiveCheck PRIVATE src)
target_compile_definitions(NetLiveCheck PRIVATE OD_ENABLE_NET=1)
# mbedTLS is not built for the browser; these are host-side tests that need
# real sockets, so on web they simply are not linked. Same guard as
# NetConnectTest above.
if(OD_ENABLE_NET AND NOT EMSCRIPTEN)
    target_link_libraries(NetLiveCheck PRIVATE MbedTLS::mbedtls MbedTLS::mbedx509 MbedTLS::mbedcrypto)
endif()

add_executable(NetConnectTimeoutTest EXCLUDE_FROM_ALL
               tests/net_connect_timeout_test.cpp
               src/net/HttpClient.cpp src/net/TlsSocket.cpp src/net/Socks5.cpp src/net/TorClient.cpp src/net/NetUrl.cpp)
target_include_directories(NetConnectTimeoutTest PRIVATE src)
target_compile_definitions(NetConnectTimeoutTest PRIVATE OD_ENABLE_NET=1)
# mbedTLS is not built for the browser; these are host-side tests that need
# real sockets, so on web they simply are not linked. Same guard as
# NetConnectTest above.
if(OD_ENABLE_NET AND NOT EMSCRIPTEN)
    target_link_libraries(NetConnectTimeoutTest PRIVATE
                          MbedTLS::mbedtls MbedTLS::mbedx509 MbedTLS::mbedcrypto)
endif()

# Only Advisor.cpp: the ordering assertions read constexpr members of AISystem,
# which need no definition, so this stays a fast pure-logic test rather than
# dragging the AI (and the whole game behind it) into the link.
add_executable(LlmInfluenceTest EXCLUDE_FROM_ALL tests/llm_influence_test.cpp
               src/llm/Advisor.cpp src/Mail.cpp)
# raylib's headers: ai/AISystem.h reaches GameStructs.h through sim/Order.h.
target_include_directories(LlmInfluenceTest PRIVATE src src/llm ${raylib_SOURCE_DIR}/src)
add_executable(ResearchGroupsTest EXCLUDE_FROM_ALL tests/research_groups_test.cpp)
add_executable(TroopTypesTest EXCLUDE_FROM_ALL tests/troop_types_test.cpp)
# The military budget's arithmetic: at 100% every rule is exactly nothing.
add_executable(MilitaryBudgetTest EXCLUDE_FROM_ALL tests/military_budget_test.cpp)
target_include_directories(MilitaryBudgetTest PRIVATE src)
# Airfields and AA sites (src/AirStructures.h).
add_executable(AirStructuresTest EXCLUDE_FROM_ALL tests/air_structures_test.cpp)
target_include_directories(AirStructuresTest PRIVATE src)
# The .odmenu model alone: parsing, inheritance, the writer, layout, animation.
add_executable(MenuModelTest EXCLUDE_FROM_ALL tests/menu_model_test.cpp
    src/menu/MenuModel.cpp src/menu/MenuJson.cpp src/menu/MenuLayout.cpp src/menu/MenuThemes.cpp
    tools/map_generator/miniz.c tools/map_generator/miniz_tdef.c
    tools/map_generator/miniz_tinfl.c tools/map_generator/miniz_zip.c)
target_include_directories(MenuModelTest PRIVATE src tools/map_generator)
add_executable(AirPartsTest EXCLUDE_FROM_ALL tests/air_parts_test.cpp)
target_include_directories(AirPartsTest PRIVATE src)
add_executable(AirMissionsTest EXCLUDE_FROM_ALL tests/air_missions_test.cpp)
target_include_directories(AirMissionsTest PRIVATE src)
target_include_directories(TroopTypesTest PRIVATE src)

add_executable(SupplyRulesTest EXCLUDE_FROM_ALL tests/supply_rules_test.cpp)
target_include_directories(SupplyRulesTest PRIVATE src)

add_executable(BattleRulesTest EXCLUDE_FROM_ALL tests/battle_rules_test.cpp)
# raylib's headers, because the test now includes GameStructs.h for the real
# Battle record and battleTrend rather than replicating them. Same reason as
# GoodsRecipeTest below: a rule tested against a copy of the struct is a rule
# tested against nothing.
target_include_directories(BattleRulesTest PRIVATE src
    $<TARGET_PROPERTY:raylib,INTERFACE_INCLUDE_DIRECTORIES>)

add_executable(CombatDepthTest EXCLUDE_FROM_ALL tests/combat_depth_test.cpp)
target_include_directories(CombatDepthTest PRIVATE src)

add_executable(ShipRouteTest EXCLUDE_FROM_ALL tests/ship_route_test.cpp)
target_include_directories(ShipRouteTest PRIVATE src)

add_executable(ArmySplitTest EXCLUDE_FROM_ALL tests/army_split_test.cpp)

# --- What a country may let go of ---
# findReleasableRegions decides what the release panel offers and what the
# bankruptcy cascade sheds. Pure -- provinces in, regions out -- so it links
# nothing: no window, no map, no game. See tests/release_rules_test.cpp.
add_executable(ReleaseRulesTest EXCLUDE_FROM_ALL tests/release_rules_test.cpp)
target_include_directories(ReleaseRulesTest PRIVATE src)

# --- Can everybody eat? ---
# The goods recipe table, and the invariant its first version broke: a country
# holding any one raw material must be able to feed its people. Twenty-seven of
# sixty-four countries could not, and it was invisible in the source. Needs
# raylib's headers only because GameStructs.h includes them; links nothing.
# See tests/goods_recipe_test.cpp.
# The border distance field's vector paths against the loop they replaced.
add_executable(BorderDistanceTest EXCLUDE_FROM_ALL
    tests/border_distance_test.cpp src/map/BorderDistance.cpp)
target_include_directories(BorderDistanceTest PRIVATE src)

add_executable(GoodsRecipeTest EXCLUDE_FROM_ALL tests/goods_recipe_test.cpp)
target_include_directories(GoodsRecipeTest PRIVATE src
    $<TARGET_PROPERTY:raylib,INTERFACE_INCLUDE_DIRECTORIES>)

# The goods market's prices, the priority dial, shortage penalties and the
# goods icons (src/GoodsMarket.h, src/GoodsIcons.cpp). No Game.
add_executable(GoodsMarketTest EXCLUDE_FROM_ALL tests/goods_market_test.cpp src/GoodsIcons.cpp)
target_include_directories(GoodsMarketTest PRIVATE src
    $<TARGET_PROPERTY:raylib,INTERFACE_INCLUDE_DIRECTORIES>)

add_executable(LocaleTest EXCLUDE_FROM_ALL
    tests/locale_test.cpp
    src/i18n/Locale.cpp
    src/i18n/Normalize.cpp
    src/i18n/Arabic.cpp)

# --- Devanagari shaping ---
# Only exists when HarfBuzz does. Proves the shipped font actually forms
# conjuncts, which is the one thing a substitution table cannot do and the
# reason the dependency is here at all. See tests/shaping_test.cpp.
if(OD_SHAPING_FOUND)
    add_executable(ShapingTest EXCLUDE_FROM_ALL tests/shaping_test.cpp)
    target_include_directories(ShapingTest PRIVATE src)
    target_link_libraries(ShapingTest ${OD_HARFBUZZ_TARGET})
endif()
target_include_directories(LocaleTest PRIVATE src)
target_link_libraries(LocaleTest odseal)

# The .odsv turn delta codec. It is both the save format and the multiplayer
# wire format, so the cases here are a round trip AND what happens when the
# bytes are a stranger's. Links SaveManager.cpp alone -- no window, no map.
add_executable(SaveDeltaTest EXCLUDE_FROM_ALL
    tests/save_delta_test.cpp
    src/SaveManager.cpp
    # SaveManager notes every write for the web build's persistence, so the
    # symbol has to exist even here, where the whole file compiles away to
    # four empty functions. See util/WebPersist.h.
    src/util/WebPersist.cpp
    tools/map_generator/miniz.c
    tools/map_generator/miniz_tdef.c
    tools/map_generator/miniz_tinfl.c
    tools/map_generator/miniz_zip.c
)
target_include_directories(SaveDeltaTest PRIVATE src tests tools/map_generator)

# Sealed fog-of-war saves: stored unreadable, read back exactly, refused when
# edited. Links odseal for the seal itself; against a prebuilt without it
# (no OD_HAS_P2) the test reports a skip.
add_executable(SaveSealTest EXCLUDE_FROM_ALL
    tests/save_seal_test.cpp
    src/SaveManager.cpp
    src/util/WebPersist.cpp
    tools/map_generator/miniz.c
    tools/map_generator/miniz_tdef.c
    tools/map_generator/miniz_tinfl.c
    tools/map_generator/miniz_zip.c
)
target_include_directories(SaveSealTest PRIVATE src tests tools/map_generator)
target_link_libraries(SaveSealTest odseal)


# The archive, not the codec beside it: create a save, write state into it,
# append turns, then open it again and demand the same world back. Links
# SaveManager.cpp alone -- no window, no GL, no map -- which is what lets it
# run on every platform in CI and, through --emit/--verify, lets one
# platform's save be read by all the others.
# --- a save survives an evening of play ---
# SaveRoundTripTest writes one archive and reads it back. This one does what a
# player does to it over hours: append, Save, append, Save, and check after
# every step that the turn history is still there AND still counted. See the
# header of the test for the report that prompted it.
add_executable(SplashTest EXCLUDE_FROM_ALL tests/splash_test.cpp)
target_include_directories(SplashTest PRIVATE src tests)

# Where the menu's snow, confetti and bats end up, and that the cursor moves them.
add_executable(MenuWeatherTest EXCLUDE_FROM_ALL tests/menu_weather_test.cpp src/MenuWeather.cpp)
target_include_directories(MenuWeatherTest PRIVATE src tests)

add_executable(SafeFileNameTest EXCLUDE_FROM_ALL tests/safe_filename_test.cpp)
target_include_directories(SafeFileNameTest PRIVATE src tests)

add_executable(SaveDurabilityTest EXCLUDE_FROM_ALL
    tests/save_durability_test.cpp
    src/SaveManager.cpp
    src/util/WebPersist.cpp
    tools/map_generator/miniz.c
    tools/map_generator/miniz_tdef.c
    tools/map_generator/miniz_tinfl.c
    tools/map_generator/miniz_zip.c
)
target_include_directories(SaveDurabilityTest PRIVATE src tests tools/map_generator)

add_executable(SaveRoundTripTest EXCLUDE_FROM_ALL
    tests/save_roundtrip_test.cpp
    src/SaveManager.cpp
    src/util/WebPersist.cpp
    tools/map_generator/miniz.c
    tools/map_generator/miniz_tdef.c
    tools/map_generator/miniz_tinfl.c
    tools/map_generator/miniz_zip.c
)
target_include_directories(SaveRoundTripTest PRIVATE src tests tools/map_generator)

# The per-turn state diffs and the in-place append: exact rebuilds, old saves,
# rewinds, appends cut short at any byte (tests/save_format_test.cpp).
add_executable(SaveFormatTest EXCLUDE_FROM_ALL
    tests/save_format_test.cpp
    src/SaveManager.cpp
    src/util/WebPersist.cpp
    tools/map_generator/miniz.c
    tools/map_generator/miniz_tdef.c
    tools/map_generator/miniz_tinfl.c
    tools/map_generator/miniz_zip.c
)
target_include_directories(SaveFormatTest PRIVATE src tests tools/map_generator)

# A real campaign's save written again turn by turn: size, append time, and
# every snapshot read back exactly. Not in run_all.sh -- it needs a long save
# to say anything (tests/save_stream_bench.cpp).
add_executable(SaveStreamBench EXCLUDE_FROM_ALL
    tests/save_stream_bench.cpp
    src/SaveManager.cpp
    src/util/WebPersist.cpp
    tools/map_generator/miniz.c
    tools/map_generator/miniz_tdef.c
    tools/map_generator/miniz_tinfl.c
    tools/map_generator/miniz_zip.c
)
target_include_directories(SaveStreamBench PRIVATE src tests tools/map_generator)


# The archive the web build writes on a timer. Built everywhere, because
# OdState.cpp is: the archiving half is plain std::filesystem and miniz.
add_executable(OdStateTest EXCLUDE_FROM_ALL
    tests/odstate_test.cpp
    src/OdState.cpp
    tools/map_generator/miniz.c
    tools/map_generator/miniz_tdef.c
    tools/map_generator/miniz_tinfl.c
    tools/map_generator/miniz_zip.c
)
target_include_directories(OdStateTest PRIVATE src tests tools/map_generator)


add_executable(GameUpdatesTest EXCLUDE_FROM_ALL
    tests/game_updates_test.cpp
    src/GameUpdates.cpp
    src/util/RunCurl.cpp
    src/util/Ed25519.cpp          # GameUpdates verifies the signed release manifest
    tools/map_generator/miniz.c
    tools/map_generator/miniz_tdef.c
    tools/map_generator/miniz_tinfl.c
    tools/map_generator/miniz_zip.c
)
target_include_directories(GameUpdatesTest PRIVATE src tests tools/map_generator)
if(OD_MODS_BACKEND STREQUAL "wamr")
    target_link_libraries(ModManagerTest vmlib)
    target_compile_definitions(ModManagerTest PRIVATE OD_MODS_WAMR=1)
endif()

# Asserts the host capability table matches sdk/abi.json in both directions.
# The language bindings under sdk/ are transcriptions of that file and cannot be
# compiled here, so this is how they are kept honest.
add_executable(ModAbiTest EXCLUDE_FROM_ALL
    tests/mod_abi_test.cpp
    src/mods/ModPackage.cpp
    src/net/ModAttest.cpp
    src/mods/ModRuntime.cpp
    src/mods/ModHost.cpp
    src/mods/ModProtected.cpp
    tools/map_generator/miniz.c
    tools/map_generator/miniz_tdef.c
    tools/map_generator/miniz_tinfl.c
    tools/map_generator/miniz_zip.c
)
target_include_directories(ModAbiTest PRIVATE src tests tools/map_generator)
if(OD_MODS_BACKEND STREQUAL "wamr")
    target_link_libraries(ModAbiTest vmlib)
    target_compile_definitions(ModAbiTest PRIVATE OD_MODS_WAMR=1)
endif()

# Drives every built example mod through mod_draw_panel against a synthetic
# world and compares the drawn output across languages. This is what catches a
# binding with its arguments in the wrong order -- every other test would pass.
add_executable(ModExamplesTest EXCLUDE_FROM_ALL
    tests/mod_examples_test.cpp
    # The catalogue behind gearbox:content, so the examples' content.add has a
    # real registry to land in rather than a bridge that answers 0.
    src/ModContent.cpp
    src/mods/ModPackage.cpp
    src/net/ModAttest.cpp
    src/mods/ModRuntime.cpp
    src/mods/ModHost.cpp
    src/mods/ModProtected.cpp
    src/mods/ModManager.cpp
    src/mods/ModUpdates.cpp
    # Same reason as ModManagerTest: modStateName goes through T().
    src/i18n/Locale.cpp
    src/i18n/Normalize.cpp
    src/i18n/Arabic.cpp
    tools/map_generator/miniz.c
    tools/map_generator/miniz_tdef.c
    tools/map_generator/miniz_tinfl.c
    tools/map_generator/miniz_zip.c
)
target_include_directories(ModExamplesTest PRIVATE src tests tools/map_generator)
target_link_libraries(ModExamplesTest odseal)   # Normalize.cpp includes odseal.h
if(OD_MODS_BACKEND STREQUAL "wamr")
    target_link_libraries(ModExamplesTest vmlib)
    target_compile_definitions(ModExamplesTest PRIVATE OD_MODS_WAMR=1)
endif()

# --- odmod-check: validate and dry-run a .odmod ---
# Ships with the SDK. Kept separate from the game on purpose: the game loads
# mods only from the mod menu, and a "load this file" flag there would defeat
# the point.
add_executable(OdmodCheck
    tools/odmod_check.cpp
    # The catalogue behind gearbox:content, so a content mod's adds succeed in
    # the dry run instead of every one reading as refused.
    src/ModContent.cpp
    src/mods/ModPackage.cpp
    src/net/ModAttest.cpp
    src/mods/ModRuntime.cpp
    src/mods/ModHost.cpp
    src/mods/ModProtected.cpp
    tools/map_generator/miniz.c
    tools/map_generator/miniz_tdef.c
    tools/map_generator/miniz_tinfl.c
    tools/map_generator/miniz_zip.c
)
set_target_properties(OdmodCheck PROPERTIES OUTPUT_NAME odmod-check)
target_include_directories(OdmodCheck PRIVATE src tests tools/map_generator)
if(OD_MODS_BACKEND STREQUAL "wamr")
    target_link_libraries(OdmodCheck vmlib)
    target_compile_definitions(OdmodCheck PRIVATE OD_MODS_WAMR=1)
endif()

# --- symbol-fill: how much of its canvas does a symbol SVG cover? ---
# Header-only nanosvg, so it needs nothing but src/renderer. Not installed:
# it is a content check for tools/normalize_symbols.py and
# tools/download_symbols.py, not something a player has any use for.
add_executable(SymbolFill tools/symbol_fill.cpp)
set_target_properties(SymbolFill PROPERTIES OUTPUT_NAME symbol-fill)
target_include_directories(SymbolFill PRIVATE src/renderer)

# --- Install rules ---
#
# THE LAYOUT IS NOT A FREE CHOICE
#
# data/ goes BESIDE the executable, because two other things already require
# exactly that and an installer that disagrees produces a game that does not
# work:
#
#   * the updater refuses an archive whose binary and data/ are not siblings,
#     and unpacks it into the executable's own directory -- see
#     GameUpdates::runUpdate() and installDir();
#   * tools/package.py builds the release zips that way, and Game::init()
#     resolves data/ from the executable to match.
#
# This file used to install to bin/ and share/OpenDoctrines/, the ordinary Unix
# prefix layout, and nothing at all read it. The game looked beside its own
# binary, found nothing, and started anyway with no fonts, no audio and no maps
# -- while the NSIS Start-menu shortcut pointed at $INSTDIR\OpenDoctrines.exe
# and the executable sat in bin/. Making the layout flat is what fixes that
# shortcut too.
#
# macOS differs in shape, not in rule: its executable is inside
# OpenDoctrines.app/Contents/MacOS/, so the bundle's data belongs at
# Contents/data/. Game::init() tries both, in that order.
if(APPLE)
    install(TARGETS OpenDoctrines BUNDLE DESTINATION .)

    # The build tree's Contents/data is a SYMLINK to ${CMAKE_SOURCE_DIR}/data
    # (the POST_BUILD step above), which is what lets a developer edit data
    # without relinking. It must never be what ships: it is an absolute path
    # into the machine that built it, so a DMG built on CI installs an app
    # pointing at a checkout under /Users/runner that the player does not have.
    # Unlink it, then install the real thing over the same name.
    #
    # file(REMOVE) unlinks the symlink itself. REMOVE_RECURSE would follow it
    # and delete the source tree's data/, so do not "tidy" this into that.
    install(CODE "file(REMOVE \"\${CMAKE_INSTALL_PREFIX}/OpenDoctrines.app/Contents/data\")")
    set(OD_INSTALL_DATA_DIR "OpenDoctrines.app/Contents/data")
    set(OD_INSTALL_BIN_DIR  "OpenDoctrines.app/Contents/MacOS")
else()
    install(TARGETS OpenDoctrines RUNTIME DESTINATION .)
    set(OD_INSTALL_DATA_DIR "data")
    set(OD_INSTALL_BIN_DIR  ".")
endif()

# OD_SHIPPED_DATA is defined near the top of this file, above the Emscripten
# block, because the web preload is built from the same list -- there is one
# answer to "what does a player receive" and all three packagers give it.

# A name that matches no file is what a stale entry looks like, and the failure
# it causes is silent: the item is simply not in the installer, and the game
# starts without it. release.py listed a "policies.json" that matched nothing
# for a long time, and shipped without audio/ for want of a line.
foreach(item IN LISTS OD_SHIPPED_DATA)
    if(NOT EXISTS "${CMAKE_SOURCE_DIR}/data/${item}")
        message(FATAL_ERROR
            "OD_SHIPPED_DATA names data/${item}, which does not exist. Either "
            "it was removed and this list is stale, or the checkout is "
            "incomplete. This list and DATA_ALLOWLIST in tools/release.py must "
            "agree with each other and with what is on disk.")
    endif()
    # An entry that names a path keeps that path in the install tree, so
    # ai/model.bin lands at data/ai/model.bin and not at data/model.bin, where
    # the game does not look. For a plain name the parent is empty and this is
    # the same rule it always was.
    get_filename_component(od_item_parent "${item}" DIRECTORY)
    if(IS_DIRECTORY "${CMAKE_SOURCE_DIR}/data/${item}")
        install(DIRECTORY "data/${item}"
                DESTINATION "${OD_INSTALL_DATA_DIR}/${od_item_parent}"
                PATTERN ".DS_Store" EXCLUDE)
    else()
        install(FILES "data/${item}"
                DESTINATION "${OD_INSTALL_DATA_DIR}/${od_item_parent}")
    endif()
endforeach()
if(EXISTS "${CMAKE_SOURCE_DIR}/LICENSE")
    install(FILES LICENSE README.md DESTINATION .)
endif()

# CPack configuration
set(CPACK_PACKAGE_NAME "OpenDoctrines")
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "A Grand Strategy Game")
if(EXISTS "${CMAKE_SOURCE_DIR}/LICENSE")
    set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_SOURCE_DIR}/LICENSE")
endif()
if(APPLE)
    set(CPACK_GENERATOR "DragNDrop")
    set(CPACK_DMG_VOLUME_NAME "OpenDoctrines")
elseif(WIN32)
    set(CPACK_GENERATOR "NSIS")

    # PER-USER, not per-machine, and this is the decision the whole installer
    # rests on. The updater works by renaming the running binary and writing
    # beside it, which needs a directory the player can write. Program Files is
    # not: an update there would need elevation the game does not ask for, and
    # would fail with a permissions error the player cannot act on.
    #
    # $LOCALAPPDATA keeps the updater working with no UAC prompt at install OR
    # update time. It is what VS Code, Discord and Chrome do, for this reason.
    set(CPACK_NSIS_INSTALL_ROOT "$LOCALAPPDATA\\\\Programs")
    set(CPACK_NSIS_DEFINES "RequestExecutionLevel user")

    set(CPACK_PACKAGE_INSTALL_DIRECTORY "OpenDoctrines")
    set(CPACK_NSIS_PACKAGE_NAME "OpenDoctrines")
    set(CPACK_NSIS_DISPLAY_NAME "OpenDoctrines")
    set(CPACK_NSIS_INSTALLED_ICON_NAME "OpenDoctrines.exe")
    set(CPACK_NSIS_ENABLE_UNINSTALL_BEFORE_INSTALL ON)
    set(CPACK_NSIS_MODIFY_PATH OFF)
    set(CPACK_NSIS_CREATE_ICONS_EXTRA
        "CreateShortCut '$SMPROGRAMS\\\\$STARTMENU_FOLDER\\\\OpenDoctrines.lnk' '$INSTDIR\\\\OpenDoctrines.exe'")
    set(CPACK_NSIS_DELETE_ICONS_EXTRA
        "Delete '$SMPROGRAMS\\\\$START_MENU\\\\OpenDoctrines.lnk'")
    # The installer's name says its architecture. CPack names it by POINTER SIZE
    # -- win32 or win64 -- so an Arm64 installer would be called ...-win64.exe,
    # the same file name as the x64 one, and the two would collide as release
    # assets. x64 keeps win64 (tools/windows_installer_test.sh looks for it);
    # x86 is already win32.
    string(TOUPPER "${CMAKE_CXX_COMPILER_ARCHITECTURE_ID}" OD_CPACK_ARCH)
    if(OD_CPACK_ARCH STREQUAL "ARM64")
        set(CPACK_SYSTEM_NAME "win-arm64")
    endif()
else()
    set(CPACK_GENERATOR "TGZ")
endif()

# The marker that tells the updater this copy is not its own to replace.
#
# Installed by the INSTALLERS only. The plain zip and the tarball do not carry
# it, so those keep updating themselves as they always have -- which is the
# point: one build serves both, and what differs is how it reached the machine.
#
# See GameUpdates::managedInstall(). Without this an installed copy would try
# to rename its own binary underneath the installer that owns it, and on
# Windows that means the uninstaller's file list stops matching what is on disk.
#
# It goes BESIDE THE EXECUTABLE, because managedInstall() looks for it at
# installDir(), which is the executable's own directory. Installing it to the
# prefix root instead is not a near miss: on Windows the marker landed at
# $INSTDIR while the game looked in $INSTDIR\bin, and on macOS it landed at the
# top of the disk image, where the player leaves it behind -- they drag the
# .app across, not the window's contents. Either way managedInstall() answered
# false and the installed copy went on updating itself, which is the one thing
# this file exists to prevent.
if(NOT EMSCRIPTEN)
    file(WRITE "${CMAKE_BINARY_DIR}/MANAGED"
         "This copy of OpenDoctrines was put here by an installer, a store or a\n"
         "package manager, so the in-game updater will not replace it. Update it\n"
         "the same way you installed it.\n\n"
         "Delete this file only if you moved the game somewhere you manage\n"
         "yourself and want it to update itself again.\n")
    install(FILES "${CMAKE_BINARY_DIR}/MANAGED" DESTINATION "${OD_INSTALL_BIN_DIR}")
endif()

include(CPack)

# ── THE GAME AS A MODULE A WEB PAGE DRIVES ──
#
# OpenDoctrinesAgent: the headless game built for the browser, with no
# renderer, no audio and no network -- the server's recipe (GAME_SOURCES with
# raylib's drawing half as stubs) plus src/web/AgentWeb.cpp, which exports the
# agent session in Game_Agent.cpp to JavaScript. An outside player in a browser
# (Open Fly's simulated fly) decides a turn in the page and this resolves
# it, under the rules the FIFO door applies. Not in ALL: the game's own web
# build does not need it.
#
#   emcmake cmake -S . -B build-agent-web -DCMAKE_BUILD_TYPE=Release
#   cmake --build build-agent-web --target OpenDoctrinesAgent
#
# gives OpenDoctrinesAgent.mjs / .wasm / .data, loadable from a page or a worker.
if(EMSCRIPTEN)
    set(AGENT_WEB_SOURCES ${GAME_SOURCES})
    list(REMOVE_ITEM AGENT_WEB_SOURCES main.cpp)
    list(APPEND AGENT_WEB_SOURCES
        src/web/AgentWeb.cpp
        src/server/ServerRaylib.cpp        # images, files, text, time -- no window
        src/server/ServerRaylibStubs.cpp)  # the drawing half, as no-ops
    add_executable(OpenDoctrinesAgent EXCLUDE_FROM_ALL ${AGENT_WEB_SOURCES})
    set_target_properties(OpenDoctrinesAgent PROPERTIES SUFFIX ".mjs")
    target_link_libraries(OpenDoctrinesAgent odseal)
    target_compile_definitions(OpenDoctrinesAgent PRIVATE
                               OD_SERVER=1 OD_ACCOUNT_ISSUER="${OD_ACCOUNT_ISSUER}")
    target_include_directories(OpenDoctrinesAgent PRIVATE
        src tools/map_generator ${CMAKE_CURRENT_BINARY_DIR}/generated
        $<TARGET_PROPERTY:raylib,INTERFACE_INCLUDE_DIRECTORIES>)
    target_compile_options(OpenDoctrinesAgent PRIVATE -fexceptions)
    target_link_options(OpenDoctrinesAgent PRIVATE
        "-fexceptions"
        "-lwebsocket.js"
        "-lidbfs.js"
        "-sFETCH=1"
        "-sMODULARIZE=1"
        "-sEXPORT_ES6=1"
        "-sEXPORT_NAME=createOpenDoctrinesAgent"
        "-sENVIRONMENT=web,worker,node"
        "--no-entry"
        "-sEXPORTED_FUNCTIONS=['_od_agent_begin','_od_agent_position','_od_agent_play','_od_agent_end_turn','_od_agent_map_seed','_malloc','_free']"
        "-sEXPORTED_RUNTIME_METHODS=['ccall','cwrap','UTF8ToString','FS']"
        "-sFORCE_FILESYSTEM=1"
        "-sWASM_BIGINT"
        "-sALLOW_MEMORY_GROWTH=1"
        "-sINITIAL_MEMORY=268435456"
        "-sMAXIMUM_MEMORY=4294967296"
        "-sSTACK_SIZE=${OD_WEB_STACK_SIZE}"
        "--preload-file" "${OD_WEB_DATA}@/data"
        "--exclude-file=*/audio/*"
        "--exclude-file=*/fonts/unifont-full.ttf")
endif()

# libdeflate into every target that compiles SaveManager.cpp, found rather than
# listed: a hand-kept list goes stale the way the odseal one did (see "Game
# target"). The property, not target_link_libraries, because the targets mix
# the plain and keyword signatures and CMake refuses to combine them.
get_property(_od_all_targets DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
foreach(_t IN LISTS _od_all_targets)
    get_target_property(_srcs ${_t} SOURCES)
    od_contains_any(_od_has_savemanager "${_srcs}" SaveManager.cpp)
    if(_srcs AND _od_has_savemanager)
        set_property(TARGET ${_t} APPEND PROPERTY LINK_LIBRARIES libdeflate_static)
    endif()
endforeach()
