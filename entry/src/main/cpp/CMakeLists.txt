# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.22)
project(orchard LANGUAGES C CXX ASM)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
get_filename_component(ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../../.." ABSOLUTE)
add_compile_options("-ffile-prefix-map=${ROOT}=.")
set(PANEL "${ROOT}/out/native-src/honguo/app/entry/src/main/cpp/macos")
add_library(orchard SHARED host.cpp display.cpp native_session.cpp video_link.cpp "${PANEL}/panel.cpp" "${PANEL}/audio_link.cpp")
target_compile_definitions(orchard PRIVATE ORCHARD_PHONE HONGUO_TEST_ROOT)
target_include_directories(orchard PRIVATE "${ROOT}/out/native-src/honguo/app/entry/src/main/cpp"
    "${ROOT}/out/native-src/honguo/app/ports/idroid")
target_include_directories(orchard PRIVATE "${ROOT}/tests" "${ROOT}/native")
target_link_libraries(orchard PRIVATE libace_napi.z.so child_process hilog_ndk.z qos native_buffer native_window native_display_manager ohaudio
    native_media_core native_media_codecbase native_media_vdec)
add_subdirectory("${ROOT}/vendor/idroid" kernel)
target_sources(ikernel PRIVATE probe.cpp runtime/mapping.cpp runtime/cache.cpp runtime/image.cpp runtime/boot.cpp
    runtime/trie.cpp runtime/chains.cpp runtime/resolver.cpp
    runtime/slides.cpp
    runtime/relocation.cpp
    runtime/lazy.cpp
    runtime/selector.cpp
    runtime/kernel_calls.cpp
    runtime/a64.cpp runtime/startup.cpp runtime/a64_test.cpp "${ROOT}/tests/a64-check.S"
    runtime/startup_bus.cpp runtime/startup_services.cpp
    runtime/startup_files.cpp
    runtime/diagnostics.cpp)
# The debug package also walks all v5 chains in the optional local runtime.
set_source_files_properties(runtime/slides.cpp runtime/startup.cpp runtime/startup_bus.cpp runtime/mapping.cpp runtime/image.cpp
    TARGET_DIRECTORY ikernel PROPERTIES COMPILE_OPTIONS "-O2")
# Callers require HWCAP_PACA before entering this translation unit.
set_source_files_properties(runtime/relocation.cpp runtime/selector.cpp runtime/a64.cpp TARGET_DIRECTORY ikernel PROPERTIES COMPILE_OPTIONS "-O2;-march=armv8.3-a")
# Compile only our small freestanding fixture. No Apple SDK, firmware or device tools.
get_filename_component(LLVM_BIN "${CMAKE_CXX_COMPILER}" DIRECTORY)
find_program(FIXTURE_CC clang HINTS "${LLVM_BIN}" NO_DEFAULT_PATH REQUIRED)
find_program(FIXTURE_LD ld64.lld HINTS "${LLVM_BIN}" NO_DEFAULT_PATH REQUIRED)
find_program(FIXTURE_READOBJ llvm-readobj HINTS "${LLVM_BIN}" NO_DEFAULT_PATH REQUIRED)
find_program(FIXTURE_OBJCOPY llvm-objcopy HINTS "${LLVM_BIN}" NO_DEFAULT_PATH REQUIRED)
find_program(FIXTURE_DUMP llvm-objdump HINTS "${LLVM_BIN}" NO_DEFAULT_PATH REQUIRED)
set(SAMPLE "${CMAKE_CURRENT_BINARY_DIR}/orchard.macho")
set(FIXTURE "${ROOT}/tests/fixture.c")
set(SERVICE "${ROOT}/tests/service.S")
set(FIXTURE_FLAGS -ffreestanding -Oz -fomit-frame-pointer -fno-stack-protector -fno-unwind-tables)
set_source_files_properties("${FIXTURE}" TARGET_DIRECTORY ikernel PROPERTIES COMPILE_OPTIONS "${FIXTURE_FLAGS}")
target_sources(ikernel PRIVATE "${FIXTURE}" "${SERVICE}" direct.cpp workers.cpp ports.cpp processes.cpp console.cpp)
add_custom_command(OUTPUT "${SAMPLE}"
  COMMAND "${FIXTURE_CC}" -target arm64-apple-ios16.0 ${FIXTURE_FLAGS} -c "${FIXTURE}" -o fixture.o
  COMMAND "${FIXTURE_CC}" -target arm64-apple-ios16.0 -c "${SERVICE}" -o service.o
  COMMAND "${FIXTURE_LD}" -arch arm64 -platform_version ios 16.0 16.0
          -e _orchard_main -o "${SAMPLE}" fixture.o service.o
  DEPENDS "${FIXTURE}" "${SERVICE}" BYPRODUCTS fixture.o service.o VERBATIM)
set(GUEST_SOURCE "${ROOT}/tests/guest.c")
set(GUEST_API "${ROOT}/tests/guest-api.S")
set(GUEST_TBD "${ROOT}/tests/OrchardTime.tbd")
set_source_files_properties(workers.cpp surfaces.cpp TARGET_DIRECTORY ikernel PROPERTIES INCLUDE_DIRECTORIES "${ROOT}/tests")
set(GUEST "${CMAKE_CURRENT_BINARY_DIR}/guest.macho")
set(GUEST_TEXT "${CMAKE_CURRENT_BINARY_DIR}/guest.text")
set(GUEST_CHECK "${CMAKE_CURRENT_SOURCE_DIR}/check-guest.cmake")
set(DRAW_SOURCE "${ROOT}/tests/draw.c")
set(DRAW "${CMAKE_CURRENT_BINARY_DIR}/OrchardDraw.dylib")
set(DRAW_TEXT "${CMAKE_CURRENT_BINARY_DIR}/draw.text")
add_custom_command(OUTPUT "${DRAW}" "${DRAW_TEXT}"
  COMMAND "${FIXTURE_CC}" -target arm64-apple-ios16.0 ${FIXTURE_FLAGS} -ffixed-x28 -c "${DRAW_SOURCE}" -o draw.o
  COMMAND "${FIXTURE_LD}" -arch arm64 -dylib -platform_version ios 16.0 16.0
          -install_name "@rpath/OrchardDraw.dylib" -o "${DRAW}" draw.o
  COMMAND "${FIXTURE_OBJCOPY}" --dump-section "__TEXT,__text=draw.text" "${DRAW}" draw.copy
  COMMAND "${CMAKE_COMMAND}" -E rm -f draw.copy
  DEPENDS "${DRAW_SOURCE}" "${ROOT}/tests/guest-abi.h" BYPRODUCTS draw.o VERBATIM)
# Only our own fixed, freestanding program is built here. No input file is
# accepted from the device, the network or a configurable payload location.
add_custom_command(OUTPUT "${GUEST}" "${GUEST_TEXT}"
  COMMAND "${FIXTURE_CC}" -target arm64-apple-ios16.0 ${FIXTURE_FLAGS} -ffixed-x28 -c "${GUEST_SOURCE}" -o guest.o
  COMMAND "${FIXTURE_LD}" -arch arm64 -platform_version ios 16.0 16.0 -e _main -o "${GUEST}" guest.o "${GUEST_TBD}" "${DRAW}"
  COMMAND "${CMAKE_COMMAND}" "-DREADOBJ=${FIXTURE_READOBJ}" -P "${GUEST_CHECK}"
  COMMAND "${FIXTURE_OBJCOPY}" --dump-section "__TEXT,__text=guest.text" "${GUEST}" guest.copy
  COMMAND "${CMAKE_COMMAND}" -E rm -f guest.copy
  DEPENDS "${GUEST_SOURCE}" "${GUEST_TBD}" "${DRAW}" "${ROOT}/tests/guest-abi.h" "${GUEST_CHECK}"
  BYPRODUCTS guest.o VERBATIM)
# The upstream file is compiled in place, without an Apple SDK. Our own
# tiny printf links into the same iOS executable and imports write.
set(HELLO_SOURCE "${ROOT}/vendor/idroid/tests/guest/hello.c")
set(MINILIB "${ROOT}/tests/minilib")
set(HELLO "${CMAKE_CURRENT_BINARY_DIR}/hello.macho")
set(HELLO_TEXT "${CMAKE_CURRENT_BINARY_DIR}/hello.text")
set(HELLO_STRINGS "${CMAKE_CURRENT_BINARY_DIR}/hello.strings")
set(HELLO_PAD "${CMAKE_CURRENT_BINARY_DIR}/hello-pad.inc")
set(HELLO_CHECK "${CMAKE_CURRENT_SOURCE_DIR}/check-hello.cmake")
set(HELLO_FLAGS -target arm64-apple-ios16.0 ${FIXTURE_FLAGS} -ffixed-x28 -nostdinc "-I${MINILIB}")
add_custom_command(OUTPUT "${HELLO}" "${HELLO_TEXT}" "${HELLO_STRINGS}" "${HELLO_PAD}"
  COMMAND "${FIXTURE_CC}" ${HELLO_FLAGS} -c "${HELLO_SOURCE}" -o hello.o
  COMMAND "${FIXTURE_CC}" ${HELLO_FLAGS} -c "${MINILIB}/printf.c" -o printf.o
  COMMAND "${FIXTURE_LD}" -arch arm64 -platform_version ios 16.0 16.0 -e _main -o "${HELLO}" hello.o printf.o "${GUEST_TBD}"
  COMMAND "${CMAKE_COMMAND}" "-DREADOBJ=${FIXTURE_READOBJ}" "-DDUMP=${FIXTURE_DUMP}" -P "${HELLO_CHECK}"
  COMMAND "${FIXTURE_OBJCOPY}" --dump-section "__TEXT,__text=hello.text"
          --dump-section "__TEXT,__cstring=hello.strings" "${HELLO}" hello.copy
  COMMAND "${CMAKE_COMMAND}" -E rm -f hello.copy
  DEPENDS "${HELLO_SOURCE}" "${MINILIB}/printf.c" "${MINILIB}/stdio.h" "${MINILIB}/unistd.h"
          "${GUEST_TBD}" "${HELLO_CHECK}"
  BYPRODUCTS hello.o printf.o VERBATIM)
# A second link of the unchanged upstream guest, using the real installation
# name and only our interface declarations. No SDK or vendor code is linked.
set(DYNAMIC "${CMAKE_CURRENT_BINARY_DIR}/dynamic.macho")
set(SYSTEM_TBD "${CMAKE_CURRENT_BINARY_DIR}/GuestSystem.tbd")
file(CONFIGURE OUTPUT "${SYSTEM_TBD}" CONTENT [=[--- !tapi-tbd-v3
archs: [ arm64 ]
platform: ios
install-name: '/usr/lib/libSystem.B.dylib'
exports:
  - archs: [ arm64 ]
    symbols: [ _getpid, _write, dyld_stub_binder ]
...
]=] @ONLY)
set(LAZY_API "${ROOT}/tests/lazy-api.S")
set(SECTIONS "${CMAKE_CURRENT_SOURCE_DIR}/guest-sections.ld")
add_custom_command(OUTPUT "${DYNAMIC}"
  COMMAND "${FIXTURE_LD}" -arch arm64 -platform_version ios 16.0 16.0 -e _main
          -o "${DYNAMIC}" hello.o printf.o "${SYSTEM_TBD}"
  DEPENDS "${HELLO}" "${SYSTEM_TBD}" VERBATIM)
target_link_options(ikernel PRIVATE "-Wl,-T,${SECTIONS}")
set_property(TARGET ikernel APPEND PROPERTY LINK_DEPENDS "${SECTIONS}")
set(RETURN_SOURCE "${ROOT}/tests/arm64e.c")
set(RETURN_TEXT "${CMAKE_CURRENT_BINARY_DIR}/return.text")
set(RETURN_CHECK "${CMAKE_CURRENT_SOURCE_DIR}/check-return.cmake")
add_custom_command(OUTPUT "${RETURN_TEXT}"
  COMMAND "${FIXTURE_CC}" -target arm64e-apple-ios16.0 -ffreestanding -O2 -mbranch-protection=pac-ret+b-key
          -c "${RETURN_SOURCE}" -o return.o
  COMMAND "${FIXTURE_LD}" -arch arm64e -platform_version ios 16.0 16.0 -e _orchard_abi -o return.macho return.o
  COMMAND "${CMAKE_COMMAND}" "-DREADOBJ=${FIXTURE_READOBJ}" "-DDUMP=${FIXTURE_DUMP}" -P "${RETURN_CHECK}"
  COMMAND "${FIXTURE_OBJCOPY}" --dump-section "__TEXT,__text=return.text" return.macho return.copy
  COMMAND "${CMAKE_COMMAND}" -E rm -f return.copy
  DEPENDS "${RETURN_SOURCE}" "${RETURN_CHECK}" BYPRODUCTS return.o return.macho VERBATIM)
configure_file(fixture.S.in fixture.S @ONLY)
add_custom_target(fixture_data DEPENDS "${DYNAMIC}" "${SAMPLE}" "${GUEST}" "${GUEST_TEXT}" "${DRAW}" "${DRAW_TEXT}" "${RETURN_TEXT}"
                  "${HELLO}" "${HELLO_TEXT}" "${HELLO_STRINGS}" "${HELLO_PAD}")
add_dependencies(ikernel fixture_data)
set_source_files_properties("${CMAKE_CURRENT_BINARY_DIR}/fixture.S" TARGET_DIRECTORY ikernel
  PROPERTIES OBJECT_DEPENDS "${DYNAMIC};${LAZY_API};${SAMPLE};${GUEST};${GUEST_TEXT};${GUEST_API};${DRAW};${DRAW_TEXT};${RETURN_TEXT};${HELLO};${HELLO_TEXT};${HELLO_STRINGS};${HELLO_PAD}")
target_sources(ikernel PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/fixture.S" layout.cpp imports.cpp surfaces.cpp)
# Keep the guest dispatcher and assembly symbols local to this shared object.
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/kernel/exports.map"
  "{ global: OrchardProbe; OrchardHostCheck; OrchardSum; OrchardHello; local: *; };\n")
set_property(TARGET ikernel APPEND PROPERTY LINK_DEPENDS "${CMAKE_CURRENT_BINARY_DIR}/kernel/exports.map")
