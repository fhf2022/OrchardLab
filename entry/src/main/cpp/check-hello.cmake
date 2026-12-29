# SPDX-License-Identifier: GPL-3.0-or-later
# Do not trust a stale layout for the upstream program's string literals.
execute_process(COMMAND "${DUMP}" --macho --section-headers hello.macho
                OUTPUT_VARIABLE view COMMAND_ERROR_IS_FATAL ANY)
foreach(name IN ITEMS __text __stubs __cstring)
  string(REGEX MATCH "${name} +([A-Fa-f0-9]+) +([A-Fa-f0-9]+)" found "${view}")
  if(NOT found)
    message(FATAL_ERROR "Missing ${name} in hello")
  endif()
  math(EXPR ${name}_size "0x${CMAKE_MATCH_1}")
  math(EXPR ${name}_addr "0x${CMAKE_MATCH_2}")
endforeach()
math(EXPR codeEnd "${__text_addr} + ${__text_size}")
math(EXPR alignment "${__text_addr} % 4096")
math(EXPR padding "${__cstring_addr} - ${__stubs_addr} - ${__stubs_size}")
if(NOT __stubs_addr EQUAL codeEnd OR NOT __stubs_size EQUAL 24 OR padding LESS 0 OR
   padding GREATER 4096 OR NOT alignment EQUAL 0 OR __cstring_size GREATER 256)
  message(FATAL_ERROR "Unsupported hello image layout")
endif()
file(WRITE "hello-pad.inc" ".space ${padding}\n")
execute_process(COMMAND "${READOBJ}" --relocations hello.macho
                OUTPUT_VARIABLE relocs COMMAND_ERROR_IS_FATAL ANY)
if(NOT relocs MATCHES "Format: Mach-O arm64" OR NOT relocs MATCHES "Relocations \\[[ \r\n\t]*\\]")
  message(FATAL_ERROR "Unexpected relocation in hello.macho")
endif()
