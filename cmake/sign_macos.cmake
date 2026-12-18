# Signs the app bundle (and the probe tool) after every build:
#   cmake -P sign_macos.cmake  -DBUNDLE=... -DIDENTITY=... -DENTITLEMENTS=... [-DTOOLS="a;b"]
#
# IDENTITY "-" signs ad hoc: enough to run on the machine that built it.
# A "Developer ID Application" identity signs for distribution, with the
# hardened runtime and a secure timestamp that notarization requires.
# Nested code is signed first, inside out, rather than with --deep.

if(IDENTITY STREQUAL "-")
    set(_flags --force --sign -)
else()
    set(_flags --force --sign "${IDENTITY}" --options runtime --timestamp)
endif()

# Copied resources carry Finder metadata and extended attributes, which a
# signature can't cover.
execute_process(COMMAND find "${BUNDLE}" -name .DS_Store -delete)
execute_process(COMMAND xattr -cr "${BUNDLE}")

function(sign)
    execute_process(COMMAND codesign ${_flags} ${ARGN} RESULT_VARIABLE rc OUTPUT_QUIET ERROR_VARIABLE err)
    if(NOT rc EQUAL 0)
        message(FATAL_ERROR "codesign failed for ${ARGN}:\n${err}")
    endif()
endfunction()

file(GLOB _libs "${BUNDLE}/Contents/Frameworks/*.dylib")
foreach(lib IN LISTS _libs)
    sign("${lib}")
endforeach()
if(IDENTITY STREQUAL "-")
    sign("${BUNDLE}")
else()
    sign(--entitlements "${ENTITLEMENTS}" "${BUNDLE}")
endif()
foreach(tool IN LISTS TOOLS)
    if(EXISTS "${tool}")
        sign("${tool}")
    endif()
endforeach()
message(STATUS "signed ${BUNDLE} (${IDENTITY})")
