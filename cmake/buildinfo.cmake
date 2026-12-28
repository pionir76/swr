# Writes OUT (a header) with the git commit the build came from and the time
# (UTC) that commit string was first built. Run on every build by the
# swr_buildinfo target; the file is rewritten only when the commit string
# changes, so an unchanged tree does not recompile anything.
#
#   e83c131               clean checkout
#   e83c131-dirty.3fa9c1  uncommitted changes (suffix = hash of the diff)
#   unknown               not a git checkout (e.g. a source tarball)

execute_process(COMMAND git rev-parse --short HEAD
                WORKING_DIRECTORY "${SRC}"
                OUTPUT_VARIABLE commit OUTPUT_STRIP_TRAILING_WHITESPACE
                RESULT_VARIABLE rc ERROR_QUIET)
if(NOT rc EQUAL 0 OR commit STREQUAL "")
    set(commit "unknown")
else()
    execute_process(COMMAND git diff HEAD
                    WORKING_DIRECTORY "${SRC}"
                    OUTPUT_VARIABLE diff ERROR_QUIET)
    if(NOT diff STREQUAL "")
        string(SHA1 diffHash "${diff}")
        string(SUBSTRING "${diffHash}" 0 6 diffHash)
        set(commit "${commit}-dirty.${diffHash}")
    endif()
endif()

set(old "")
if(EXISTS "${OUT}")
    file(READ "${OUT}" old)
endif()
if(NOT old MATCHES "SR_BUILD_COMMIT \"${commit}\"")
    # Yocto sets SOURCE_DATE_EPOCH, which string(TIMESTAMP) would return instead
    # of the real time.
    unset(ENV{SOURCE_DATE_EPOCH})
    string(TIMESTAMP now "%Y-%m-%dT%H:%M:%SZ" UTC)
    file(WRITE "${OUT}" "#pragma once\n#define SR_BUILD_COMMIT \"${commit}\"\n#define SR_BUILD_TIME \"${now}\"\n")
endif()
