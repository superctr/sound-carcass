# The build's version for the editor's ABOUT page: in a source archive its VERSION file, in a git
# checkout the commit (marked when the tree has changes) and its date, else "unknown"; written only when it changes:
#   cmake -DSOURCE=<dir> -DOUTPUT=<file> -P version.cmake
if(EXISTS "${SOURCE}/VERSION")
	file(STRINGS "${SOURCE}/VERSION" text LIMIT_COUNT 1)
else()
	execute_process(COMMAND git describe --always --dirty --tags WORKING_DIRECTORY "${SOURCE}"
		OUTPUT_VARIABLE commit OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET RESULT_VARIABLE failed)
	execute_process(COMMAND git log -1 --format=%cs WORKING_DIRECTORY "${SOURCE}"
		OUTPUT_VARIABLE date OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
	if(failed OR NOT commit)
		set(text "unknown")
	else()
		set(text "${commit} (${date})")
	endif()
endif()
file(WRITE "${OUTPUT}.tmp" "${text}")
file(COPY_FILE "${OUTPUT}.tmp" "${OUTPUT}" ONLY_IF_DIFFERENT)
