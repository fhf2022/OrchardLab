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
target_compile_definitions(ikernel PRIVATE HONGUO_DISK_WORKER HONGUO_DEBUG_FAULTS ORCHARD_FRAMES)
target_include_directories(ikernel PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")

# Match Honguo's debug session ABI including its own three-file smoke test.
add_library(honguo_ikernel SHARED session.cpp "${app}/macos/child.cpp" "${app}/macos/supervisor.cpp"
    "${app}/fixtures/ikernel_guest.S" "${app}/fixtures/ikernel_root.c" $<TARGET_OBJECTS:ikernel>)
include("${port}/ohos/links.cmake")
honguo_guest_links(honguo_ikernel)
target_compile_definitions(honguo_ikernel PRIVATE HONGUO_TEST_ROOT)
target_compile_options(honguo_ikernel PRIVATE -O2 -Wall -Wextra -fvisibility=hidden)
target_include_directories(honguo_ikernel PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${app}" "${port}" "${sources}/idroid")
set(exports "${CMAKE_CURRENT_SOURCE_DIR}/exports.map")
target_link_options(honguo_ikernel PRIVATE "-Wl,--version-script=${exports}" "-Wl,-z,defs")
set_property(TARGET honguo_ikernel APPEND PROPERTY LINK_DEPENDS "${exports}")

# Like Honguo's installer this module owns the Go scheduler until its
# dedicated, disposable installer process exits.
add_library(orchard_prepare SHARED installer/entry.cpp "${port}/ohos/installer/tls_slot.S")
target_compile_options(orchard_prepare PRIVATE -fvisibility=hidden -Wall -Wextra)
target_link_options(orchard_prepare PRIVATE "-Wl,--exclude-libs,ALL" "-Wl,-z,nodelete" "-Wl,-z,defs")
target_link_libraries(orchard_prepare PRIVATE "${root}/out/go/build/fwprep.a" libz.so)

# Keep Vulkan, the Metal translator, and driver callbacks out of the UI and
# the Darwin processes. Run the same Honguo graphics host over Wire v3.
option(ORCHARD_GPU "Build the optional iOS Metal to Vulkan process" OFF)
if(ORCHARD_GPU)
    set(gpu_dir "${root}/out/gpu")
    set(host "${sources}/idroid/gpu/host")
    add_library(reims_vgpu SHARED IMPORTED)
    set_target_properties(reims_vgpu PROPERTIES IMPORTED_LOCATION "${gpu_dir}/libreims_vgpu.so")
    add_library(orchard_graphics SHARED "${app}/macos/graphics_child.cpp" "${app}/macos/graphics_probe.cpp"
        "${host}/gpu-host.cpp")
    target_compile_definitions(orchard_graphics PRIVATE HONGUO_TEST_ROOT HONGUO_VGPU ORCHARD_PHONE)
    target_compile_options(orchard_graphics PRIVATE -O2 -Wall -Wextra -Wno-unused-parameter -fvisibility=hidden)
    target_link_options(orchard_graphics PRIVATE "-Wl,-z,defs")
    target_include_directories(orchard_graphics PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${port}" "${sources}/idroid/kernel" "${host}"
        "${gpu_dir}/include")
    target_link_libraries(orchard_graphics PRIVATE reims_vgpu libipc_capi.so libvulkan.so)
    honguo_link_sockets(orchard_graphics)
    target_compile_definitions(honguo_ikernel PRIVATE ORCHARD_HAS_GRAPHICS)
endif()
