# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.22)
project(orchard_native LANGUAGES C CXX ASM)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
get_filename_component(root "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)
set(sources "${root}/out/native-src")
set(port "${sources}/honguo/app/ports/idroid")
set(app "${sources}/honguo/app/entry/src/main/cpp")
set(HONGUO_EMBED_IKERNEL ON)
set(HONGUO_HOST_INCLUDE "${port}")
add_compile_options("-ffile-prefix-map=${root}=.")
add_subdirectory("${sources}/idroid" ikernel)
target_compile_options(ikernel PRIVATE -O2)
target_compile_definitions(ikernel PRIVATE HONGUO_DISK_WORKER HONGUO_DEBUG_FAULTS)

# Match Honguo's debug session ABI including its own three-file smoke test.
add_library(honguo_ikernel SHARED session.cpp "${app}/macos/child.cpp" "${app}/macos/supervisor.cpp"
    "${app}/fixtures/ikernel_guest.S" "${app}/fixtures/ikernel_root.c" $<TARGET_OBJECTS:ikernel>)
include("${port}/ohos/links.cmake")
honguo_guest_links(honguo_ikernel)
target_compile_definitions(honguo_ikernel PRIVATE HONGUO_TEST_ROOT)
target_compile_options(honguo_ikernel PRIVATE -O2 -Wall -Wextra -fvisibility=hidden)
target_include_directories(honguo_ikernel PRIVATE "${app}" "${port}" "${sources}/idroid")
set(exports "${CMAKE_CURRENT_SOURCE_DIR}/exports.map")
target_link_options(honguo_ikernel PRIVATE "-Wl,--version-script=${exports}" "-Wl,-z,defs")
set_property(TARGET honguo_ikernel APPEND PROPERTY LINK_DEPENDS "${exports}")

# Like Honguo's installer this module owns the Go scheduler until its
# dedicated, disposable installer process exits.
add_library(orchard_prepare SHARED installer/entry.cpp "${port}/ohos/installer/tls_slot.S")
target_compile_options(orchard_prepare PRIVATE -fvisibility=hidden -Wall -Wextra)
target_link_options(orchard_prepare PRIVATE "-Wl,--exclude-libs,ALL" "-Wl,-z,nodelete" "-Wl,-z,defs")
target_link_libraries(orchard_prepare PRIVATE "${root}/out/go/build/fwprep.a" libz.so)
