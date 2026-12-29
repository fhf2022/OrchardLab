# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.22)
project(orchard LANGUAGES CXX ASM)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
get_filename_component(ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../../.." ABSOLUTE)
add_compile_options("-ffile-prefix-map=${ROOT}=.")
add_library(orchard SHARED host.cpp)
target_link_libraries(orchard PRIVATE libace_napi.z.so child_process hilog_ndk.z)
add_subdirectory("${ROOT}/vendor/idroid" kernel)
target_sources(ikernel PRIVATE probe.cpp)
# Keep the guest dispatcher and assembly symbols local to this shared object.
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/kernel/exports.map"
  "{ global: OrchardProbe; OrchardHostCheck; local: *; };\n")
set_property(TARGET ikernel APPEND PROPERTY LINK_DEPENDS "${CMAKE_CURRENT_BINARY_DIR}/kernel/exports.map")
