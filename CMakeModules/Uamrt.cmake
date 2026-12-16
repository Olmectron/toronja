# SPDX-FileCopyrightText: Azahar Emulator Project
# Copyright(c) 2026: PalindromicBreadLoaf(palindromicbreadloaf@tuta.com)
# SPDX-License-Identifier: GPL-3.0-or-later

# libuamrt, the Switch 1 runtime shader compiler (SPIR-V to DKSH with Mesa's NAK), loaded from
# uamrt.dnro by libnx-dlink. docker/switch1/build-uamrt.sh builds both into externals/.
if (EXISTS "${CMAKE_SOURCE_DIR}/externals/libuamrt/dnro/uamrt_dnro_host.c")
    set(_uamrt_default "${CMAKE_SOURCE_DIR}/externals/libuamrt")
else()
    set(_uamrt_default "${CMAKE_SOURCE_DIR}/../libuamrt")
endif()
if (EXISTS "${CMAKE_SOURCE_DIR}/externals/libnx-dlink/lib/libdlink.a")
    set(_dlink_default "${CMAKE_SOURCE_DIR}/externals/libnx-dlink")
else()
    set(_dlink_default "${CMAKE_SOURCE_DIR}/../libnx-dlink")
endif()
set(UAMRT_ROOT "${_uamrt_default}" CACHE PATH "libuamrt checkout with the built module")
set(DLINK_ROOT "${_dlink_default}" CACHE PATH "libnx-dlink checkout containing lib/libdlink.a")

# The module, packed into the romfs by src/citra_switch.
set(UAMRT_DNRO "${UAMRT_ROOT}/build-dnro/source/uamrt.dnro" CACHE INTERNAL "")
set(_uamrt_sources
    "${UAMRT_ROOT}/dnro/uamrt_dnro_host.c"
    "${UAMRT_ROOT}/dnro/uamrt_dnro_stubs.c"
    "${UAMRT_ROOT}/build-dnro/source/uamrt_dnro_imports.c"
)

foreach(_f ${_uamrt_sources} "${UAMRT_DNRO}" "${DLINK_ROOT}/lib/libdlink.a")
    if (NOT EXISTS "${_f}")
        message(FATAL_ERROR "${_f} not found. Build uamrt.dnro and libdlink with "
            "docker/switch1/build-uamrt.sh (or point UAMRT_ROOT and DLINK_ROOT at them).")
    endif()
endforeach()

add_library(uamrt_dnro STATIC ${_uamrt_sources})
target_include_directories(uamrt_dnro
    PUBLIC "${UAMRT_ROOT}/include" "${UAMRT_ROOT}/dnro" "${DLINK_ROOT}/include"
    PRIVATE "$ENV{DEVKITPRO}/libnx/include")
target_compile_definitions(uamrt_dnro PRIVATE __SWITCH__)
set_target_properties(uamrt_dnro PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
target_link_libraries(uamrt_dnro PUBLIC "${DLINK_ROOT}/lib/libdlink.a")
target_disable_warnings(uamrt_dnro)
target_compile_options(uamrt_dnro PRIVATE -Wno-error)
