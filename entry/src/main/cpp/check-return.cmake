# SPDX-License-Identifier: GPL-3.0-or-later
# DevEco LLD 15 labels its linked image ARM64_ALL. Check the actual object
# subtype and the compiler's signed-return instructions, not that label.
execute_process(COMMAND "${READOBJ}" --file-headers --relocations return.o
                OUTPUT_VARIABLE object COMMAND_ERROR_IS_FATAL ANY)
if(NOT object MATCHES "CPU_SUBTYPE_ARM64E")
  message(FATAL_ERROR "Expected an arm64e object")
endif()
execute_process(COMMAND "${DUMP}" --macho -d --mattr=+pauth return.macho
                OUTPUT_VARIABLE code COMMAND_ERROR_IS_FATAL ANY)
if(NOT code MATCHES "_orchard_abi:[\r\n]+100004000:[^\r\n]*pacib" OR
   NOT code MATCHES "[ \t]bl[ \t]+_checked" OR NOT code MATCHES "[ \t]retab")
  message(FATAL_ERROR "Expected a nested call with compiler-generated return authentication")
endif()
