# empty if this isn't a git clone
execute_process(COMMAND git describe --always --dirty=+changes --exclude=* --abbrev=10
  OUTPUT_VARIABLE version OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
file(CONFIGURE OUTPUT "${OUTPUT}" CONTENT "#pragma once\n\n#define SAMEFRAME_VERSION \"${version}\"\n")
