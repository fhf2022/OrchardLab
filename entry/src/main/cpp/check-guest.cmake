# SPDX-License-Identifier: GPL-3.0-or-later
# The single, project-owned main must not depend on storage outside __text.
execute_process(COMMAND "${READOBJ}" --relocations guest.o
                OUTPUT_VARIABLE relocs COMMAND_ERROR_IS_FATAL ANY)
if(NOT relocs MATCHES "Format: Mach-O arm64" OR NOT relocs MATCHES "Relocations \\[[ \r\n\t]*\\]")
  message(FATAL_ERROR "The freestanding iOS entry must be ARM64 and relocation-free")
endif()
