# Copyright (C) 2019 Intel Corporation.  All rights reserved.
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

set (PLATFORM_SHARED_DIR ${CMAKE_CURRENT_LIST_DIR})

add_definitions(-DBH_PLATFORM_OD_POSIX)

include_directories(${PLATFORM_SHARED_DIR})

# This file lives in the game, not in WAMR, so the shared POSIX sources are
# found through WAMR's tree rather than beside it.
set (_od_wamr_platform_dir ${WAMR_ROOT_DIR}/core/shared/platform)
include_directories(${_od_wamr_platform_dir}/include)

# NetBSD has an mremap, with a different signature and no MREMAP_MAYMOVE, which
# WAMR's symbol check accepts and its call then does not compile against.
# SerenityOS has one without that flag too. Deciding the answer first makes WAMR
# use its portable fallback instead.
if (CMAKE_SYSTEM_NAME STREQUAL "NetBSD" OR CMAKE_SYSTEM_NAME STREQUAL "SerenityOS")
    set (MREMAP_EXISTS 0 CACHE INTERNAL "")
endif ()

include (${_od_wamr_platform_dir}/common/posix/platform_api_posix.cmake)

file (GLOB_RECURSE source_all ${PLATFORM_SHARED_DIR}/*.c)

set (PLATFORM_SHARED_SOURCE ${source_all} ${PLATFORM_COMMON_POSIX_SOURCE})

file (GLOB header ${_od_wamr_platform_dir}/include/*.h)
LIST (APPEND RUNTIME_LIB_HEADER_LIST ${header})
