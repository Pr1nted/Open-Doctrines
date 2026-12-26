cmake_minimum_required(VERSION 3.20)
project(mygrant VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# MicroFahr compiler (optional — falls back to C++ stubs if not found)
find_program(MFC_COMPILER mfc HINTS /opt/homebrew/bin $ENV{FAHR_HOME}/bin)
if(MFC_COMPILER)
    message(STATUS "MicroFahr compiler found: ${MFC_COMPILER}")
    set(MYGRANT_USE_MFAHR ON)
else()
    message(STATUS "MicroFahr compiler not found — using C++ fallback for translation core")
    set(MYGRANT_USE_MFAHR OFF)
endif()

# mbedTLS — required for both OD WebSocket (TLS) and GD5 TLS TCP transport.
# When included as a subdirectory of OD, the parent already provides mbedtls
# targets; skip the search entirely.
if(TARGET mbedtls)
    set(MBEDTLS_LIBRARIES mbedtls mbedx509 mbedcrypto)
    set(MBEDTLS_INCLUDE_DIRS "")
    message(STATUS "mygrant: using parent project's mbedTLS targets")
else()
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(MBEDTLS IMPORTED_TARGET mbedtls mbedx509 mbedcrypto)
    endif()

    if(NOT MBEDTLS_FOUND)
        find_package(MbedTLS QUIET)
    endif()

    if(NOT MBEDTLS_FOUND AND NOT TARGET PkgConfig::MBEDTLS)
        include(FetchContent)
        set(ENABLE_TESTING OFF CACHE BOOL "" FORCE)
        set(ENABLE_PROGRAMS OFF CACHE BOOL "" FORCE)
        FetchContent_Declare(
            mbedtls
            GIT_REPOSITORY https://github.com/Mbed-TLS/mbedtls.git
            GIT_TAG        v3.6.7
        )
        FetchContent_MakeAvailable(mbedtls)
        set(MBEDTLS_LIBRARIES mbedtls mbedx509 mbedcrypto)
        set(MBEDTLS_INCLUDE_DIRS ${mbedtls_SOURCE_DIR}/include)
        if(CMAKE_C_COMPILER_ID STREQUAL "Clang" OR CMAKE_C_COMPILER_ID STREQUAL "AppleClang")
            target_compile_options(mbedcrypto PRIVATE -Wno-unterminated-string-initialization)
            target_compile_options(mbedx509 PRIVATE -Wno-unterminated-string-initialization)
            target_compile_options(mbedtls PRIVATE -Wno-unterminated-string-initialization)
        endif()
        message(STATUS "mbedTLS fetched from source (v3.6.7)")
    else()
        if(TARGET PkgConfig::MBEDTLS)
            set(MBEDTLS_LIBRARIES PkgConfig::MBEDTLS)
            message(STATUS "mbedTLS found via pkg-config")
        else()
            message(STATUS "mbedTLS found via cmake")
        endif()
    endif()
endif()

# The bridge is a standalone CLI proxy — no raw sockets on Emscripten.
if(EMSCRIPTEN)
    message(STATUS "Mygrant bridge: skipping on Emscripten (no raw socket access)")
    return()
endif()

# Bridge library
add_library(mygrant_bridge STATIC
    src/od_codec.cpp
    src/gd5_codec.cpp
    src/fahr_ffi.cpp
    src/bridge.cpp
    src/transport_gd5.cpp
    src/transport_ws.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/net/WsHandshake.cpp
)
target_include_directories(mygrant_bridge PUBLIC src/)
target_include_directories(mygrant_bridge PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src/net/)
if(MBEDTLS_INCLUDE_DIRS)
    target_include_directories(mygrant_bridge PRIVATE ${MBEDTLS_INCLUDE_DIRS})
endif()
# Dragoman — map format converter (optional; enables map bundle translation).
set(DRAGOMAN_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../dragoman" CACHE PATH
    "Path to Dragoman source tree (sibling checkout)")
if(EXISTS "${DRAGOMAN_DIR}/include/dragoman/dragoman.h")
    message(STATUS "Dragoman found at ${DRAGOMAN_DIR}")
    target_compile_definitions(mygrant_bridge PUBLIC MYGRANT_HAS_DRAGOMAN=1)
    target_include_directories(mygrant_bridge PRIVATE "${DRAGOMAN_DIR}/include")
    # Prefer the build/ output; fall back to cmake-build-debug/.
    find_library(DRAGOMAN_LIB dragoman
        PATHS "${DRAGOMAN_DIR}/build" "${DRAGOMAN_DIR}/cmake-build-debug"
        NO_DEFAULT_PATH)
    if(DRAGOMAN_LIB)
        target_link_libraries(mygrant_bridge PUBLIC ${DRAGOMAN_LIB})
        message(STATUS "  linked ${DRAGOMAN_LIB}")
    else()
        message(WARNING "  dragoman header found but no library — map conversion disabled")
        target_compile_definitions(mygrant_bridge PUBLIC MYGRANT_HAS_DRAGOMAN=0)
    endif()
else()
    message(STATUS "Dragoman not found — map bundle conversion disabled")
    target_compile_definitions(mygrant_bridge PUBLIC MYGRANT_HAS_DRAGOMAN=0)
endif()

target_link_libraries(mygrant_bridge PUBLIC ${MBEDTLS_LIBRARIES})
# Winsock on Windows.
if(WIN32)
    target_link_libraries(mygrant_bridge PUBLIC ws2_32)
endif()

option(MYGRANT_BUILD_CLI "Build the mygrant bridge CLI executable" ON)
option(MYGRANT_BUILD_TESTS "Build mygrant tests" ON)

if(MYGRANT_BUILD_CLI)
    add_executable(odmcl src/main.cpp)
    target_link_libraries(odmcl PRIVATE mygrant_bridge)
endif()

if(NOT MYGRANT_BUILD_TESTS)
    return()
endif()

# Tests
enable_testing()
add_executable(mygrant_test
    tests/translate_test.cpp
)
target_link_libraries(mygrant_test PRIVATE mygrant_bridge)
add_test(NAME mygrant_translate COMMAND mygrant_test)

add_executable(mygrant_ffi_test
    tests/fahr_ffi_test.cpp
)
target_link_libraries(mygrant_ffi_test PRIVATE mygrant_bridge)
add_test(NAME mygrant_ffi COMMAND mygrant_ffi_test)

add_executable(mygrant_gd5_test
    tests/gd5_codec_test.cpp
)
target_link_libraries(mygrant_gd5_test PRIVATE mygrant_bridge)
add_test(NAME mygrant_gd5 COMMAND mygrant_gd5_test)

add_executable(mygrant_od_test
    tests/od_codec_test.cpp
)
target_link_libraries(mygrant_od_test PRIVATE mygrant_bridge)
add_test(NAME mygrant_od COMMAND mygrant_od_test)
