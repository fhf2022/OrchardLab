# SPDX-License-Identifier: GPL-3.0-or-later
# Restrict references to direct calls to our seven declared imports.
execute_process(COMMAND "${READOBJ}" --relocations guest.o
                OUTPUT_VARIABLE relocs COMMAND_ERROR_IS_FATAL ANY)
string(REGEX MATCHALL "ARM64_RELOC_[^\r\n]+" refs "${relocs}")
list(SORT refs)
if(NOT relocs MATCHES "Format: Mach-O arm64" OR
   NOT refs STREQUAL "ARM64_RELOC_BRANCH26 0 _getpid;ARM64_RELOC_BRANCH26 0 _getppid;ARM64_RELOC_BRANCH26 0 _gettimeofday;ARM64_RELOC_BRANCH26 0 _mach_timebase_info;ARM64_RELOC_BRANCH26 0 _orchard_draw;ARM64_RELOC_BRANCH26 0 _orchard_framebuffer;ARM64_RELOC_BRANCH26 0 _write")
  message(FATAL_ERROR "Unexpected iOS sample dependency: ${refs}")
endif()
foreach(image IN ITEMS guest.macho draw.o OrchardDraw.dylib)
  execute_process(COMMAND "${READOBJ}" --relocations "${image}"
                  OUTPUT_VARIABLE relocs COMMAND_ERROR_IS_FATAL ANY)
  if(NOT relocs MATCHES "Format: Mach-O arm64" OR NOT relocs MATCHES "Relocations \\[[ \r\n\t]*\\]")
    message(FATAL_ERROR "Unexpected relocation in ${image}")
  endif()
endforeach()
