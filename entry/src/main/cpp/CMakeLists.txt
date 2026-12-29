# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.22)
project(orchard LANGUAGES C CXX ASM)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
get_filename_component(ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../../.." ABSOLUTE)
add_compile_options("-ffile-prefix-map=${ROOT}=.")
add_library(orchard SHARED host.cpp)
target_link_libraries(orchard PRIVATE libace_napi.z.so child_process hilog_ndk.z)
add_subdirectory("${ROOT}/vendor/idroid" kernel)
target_sources(ikernel PRIVATE probe.cpp)
# Compile only our small freestanding fixture. No Apple SDK, firmware or device tools.
get_filename_component(LLVM_BIN "${CMAKE_CXX_COMPILER}" DIRECTORY)
find_program(FIXTURE_CC clang HINTS "${LLVM_BIN}" NO_DEFAULT_PATH REQUIRED)
find_program(FIXTURE_LD ld64.lld HINTS "${LLVM_BIN}" NO_DEFAULT_PATH REQUIRED)
set(SAMPLE "${CMAKE_CURRENT_BINARY_DIR}/orchard.macho")
set(FIXTURE "${ROOT}/tests/fixture.c")
set(SERVICE "${ROOT}/tests/service.S")
set(FIXTURE_FLAGS -ffreestanding -Oz -fomit-frame-pointer -fno-stack-protector -fno-unwind-tables)
set_source_files_properties("${FIXTURE}" TARGET_DIRECTORY ikernel PROPERTIES COMPILE_OPTIONS "${FIXTURE_FLAGS}")
target_sources(ikernel PRIVATE "${FIXTURE}" "${SERVICE}" direct.cpp workers.cpp ports.cpp)
add_custom_command(OUTPUT "${SAMPLE}"
  COMMAND "${FIXTURE_CC}" -target arm64-apple-ios16.0 ${FIXTURE_FLAGS} -c "${FIXTURE}" -o fixture.o
  COMMAND "${FIXTURE_CC}" -target arm64-apple-ios16.0 -c "${SERVICE}" -o service.o
  COMMAND "${FIXTURE_LD}" -arch arm64 -platform_version ios 16.0 16.0
          -e _orchard_main -o "${SAMPLE}" fixture.o service.o
  DEPENDS "${FIXTURE}" "${SERVICE}" BYPRODUCTS fixture.o service.o VERBATIM)
configure_file(fixture.S.in fixture.S @ONLY)
add_custom_target(fixture_data DEPENDS "${SAMPLE}")
add_dependencies(ikernel fixture_data)
set_source_files_properties("${CMAKE_CURRENT_BINARY_DIR}/fixture.S" TARGET_DIRECTORY ikernel
  PROPERTIES OBJECT_DEPENDS "${SAMPLE}")
target_sources(ikernel PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/fixture.S" layout.cpp)
# Keep the guest dispatcher and assembly symbols local to this shared object.
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/kernel/exports.map"
  "{ global: OrchardProbe; OrchardHostCheck; local: *; };\n")
set_property(TARGET ikernel APPEND PROPERTY LINK_DEPENDS "${CMAKE_CURRENT_BINARY_DIR}/kernel/exports.map")
