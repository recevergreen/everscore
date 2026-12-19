cmake_minimum_required(VERSION 3.24)

# Must precede project(): baked into the compiler checks. Ignored elsewhere.
set(CMAKE_OSX_DEPLOYMENT_TARGET 12.0 CACHE STRING "Oldest macOS everscore runs on")
set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64" CACHE STRING "Universal: Apple silicon and Intel")

project(everscore VERSION 2.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# The Python app's PyInstaller uses build/ and dist/ at the repo root; keep the
# native build out of them.
if(CMAKE_BINARY_DIR STREQUAL CMAKE_SOURCE_DIR)
    message(FATAL_ERROR "Configure out of tree: cmake -S . -B out")
endif()

# Windows builds are cross-compiled from macOS with cmake/llvm-mingw.cmake.
# Link the C++ runtime statically so the .exe needs no libc++/unwind DLLs.
if(MINGW)
    add_link_options(-static)
endif()

if(MSVC)
    add_compile_options(/W4 /permissive-)
else()
    add_compile_options(-Wall -Wextra -Wpedantic)
endif()

# ---------------------------------------------------------------------------
# Core: scoreboard protocol, serial, UDP, packets, settings. No SDL, so it
# builds and tests headless on every platform.
# ---------------------------------------------------------------------------
add_library(everscore_core STATIC
    src/core/color.cpp
    src/core/daktronics.cpp
    src/core/game_packet.cpp
    src/core/json.cpp
    src/core/log.cpp
    src/core/scoreboard.cpp
    src/core/serial_port_common.cpp
    src/core/session.cpp
    src/core/settings.cpp
    src/core/udp_socket.cpp
)
target_include_directories(everscore_core PUBLIC src)

if(WIN32)
    target_sources(everscore_core PRIVATE src/core/serial_port_win.cpp)
    target_link_libraries(everscore_core PUBLIC ws2_32 setupapi advapi32)
else()
    target_sources(everscore_core PRIVATE src/core/serial_port_posix.cpp)
endif()

if(APPLE)
    target_link_libraries(everscore_core PUBLIC "-framework CoreFoundation" "-framework IOKit")
endif()

find_package(Threads REQUIRED)
target_link_libraries(everscore_core PUBLIC Threads::Threads)

# ---------------------------------------------------------------------------
# Vendored dependencies (vendor/build_deps.sh), static.
# ---------------------------------------------------------------------------
if(WIN32)
    set(EVERSCORE_DEPS "${CMAKE_SOURCE_DIR}/vendor/windows-x64")
else()
    set(EVERSCORE_DEPS "${CMAKE_SOURCE_DIR}/vendor/macos")
endif()
if(NOT EXISTS "${EVERSCORE_DEPS}/lib/cmake/SDL3/SDL3Config.cmake")
    message(FATAL_ERROR "Dependencies not built: run vendor/build_deps.sh "
                        "${CMAKE_SYSTEM_NAME} target (macos or windows-x64) first.")
endif()
# Force the vendored copies even if a stale cache found Homebrew's.
set(SDL3_DIR "${EVERSCORE_DEPS}/lib/cmake/SDL3" CACHE PATH "" FORCE)
set(SDL3_image_DIR "${EVERSCORE_DEPS}/lib/cmake/SDL3_image" CACHE PATH "" FORCE)
list(PREPEND CMAKE_FIND_ROOT_PATH "${EVERSCORE_DEPS}")
list(PREPEND CMAKE_PREFIX_PATH "${EVERSCORE_DEPS}")
find_package(SDL3 3.4 REQUIRED CONFIG COMPONENTS SDL3-static)
find_package(SDL3_image REQUIRED CONFIG)

# SDL3_ttf's static package config goes looking for FreeType/HarfBuzz through
# pkg-config; the libraries are right here, so wire them up directly.
add_library(everscore_text INTERFACE)
target_include_directories(everscore_text INTERFACE "${EVERSCORE_DEPS}/include")
target_link_libraries(everscore_text INTERFACE
    "${EVERSCORE_DEPS}/lib/libSDL3_ttf.a"
    "${EVERSCORE_DEPS}/lib/libharfbuzz.a"
    "${EVERSCORE_DEPS}/lib/libfreetype.a"
    SDL3::SDL3-static)

# ---------------------------------------------------------------------------
# The app
# ---------------------------------------------------------------------------
add_executable(everscore WIN32 MACOSX_BUNDLE
    src/app/control_panel.cpp
    src/app/dialogs_common.cpp
    src/app/fonts.cpp
    src/app/io_threads.cpp
    src/app/main.cpp
    src/app/ndi.cpp
    src/app/scorebug.cpp
    src/app/ui/painter.cpp
    src/app/ui/widgets.cpp
)
if(APPLE)
    enable_language(OBJCXX)
    target_sources(everscore PRIVATE src/app/platform_mac.mm src/app/dialogs_mac.mm src/app/splash_video_mac.mm)
    set_source_files_properties(src/app/platform_mac.mm src/app/dialogs_mac.mm src/app/splash_video_mac.mm
                                PROPERTIES COMPILE_FLAGS "-fobjc-arc")
    target_link_libraries(everscore PRIVATE "-framework Cocoa" "-framework CoreText" "-framework AVFoundation"
                                            "-framework CoreMedia" "-framework CoreVideo")
else()
    target_sources(everscore PRIVATE src/app/platform_other.cpp src/app/dialogs_win.cpp src/app/splash_video_win.cpp)
    target_link_libraries(everscore PRIVATE comdlg32 mfplat mfreadwrite mfuuid ole32 d3d11)
endif()
target_link_libraries(everscore PRIVATE everscore_core everscore_text SDL3_image::SDL3_image-static SDL3::SDL3-static)
target_compile_definitions(everscore PRIVATE EVERSCORE_SOURCE_DIR="${CMAKE_SOURCE_DIR}")

# ---------------------------------------------------------------------------
# Packaging: everything the app needs sits next to the binary, so the build
# output is the release. macOS: everscore.app/Contents/{MacOS,Resources,
# Frameworks}. Windows: everscore.exe beside media\.
# ---------------------------------------------------------------------------
if(APPLE)
    configure_file(cmake/Info.plist.in "${CMAKE_BINARY_DIR}/Info.plist" @ONLY)
    set_target_properties(everscore PROPERTIES MACOSX_BUNDLE_INFO_PLIST "${CMAKE_BINARY_DIR}/Info.plist")
    set(EVERSCORE_RESOURCES "$<TARGET_BUNDLE_CONTENT_DIR:everscore>/Resources")
    # Resources and the signature are refreshed on every build, not only when
    # the executable relinks: a changed Info.plist or media file must still
    # end up in a validly signed bundle.
    add_custom_target(everscore_bundle ALL DEPENDS everscore)
    add_custom_command(TARGET everscore_bundle POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "${EVERSCORE_RESOURCES}"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_SOURCE_DIR}/icon.icns" "${EVERSCORE_RESOURCES}/icon.icns"
        COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different "${CMAKE_SOURCE_DIR}/media" "${EVERSCORE_RESOURCES}/media"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_SOURCE_DIR}/LICENSE" "${CMAKE_SOURCE_DIR}/THIRD_PARTY_NOTICES.md"
                "${EVERSCORE_RESOURCES}/"
        VERBATIM)
    # The NDI runtime, when the NDI SDK is installed on the build machine.
    # Loaded at run time (src/app/ndi.cpp), so a build without it still works;
    # NDI is just unavailable.
    set(NDI_SDK_DIR "/Library/NDI SDK for Apple" CACHE PATH "NDI SDK for Apple")
    if(EXISTS "${NDI_SDK_DIR}/lib/macOS/libndi.dylib")
        set(EVERSCORE_FRAMEWORKS "$<TARGET_BUNDLE_CONTENT_DIR:everscore>/Frameworks")
        add_custom_command(TARGET everscore_bundle POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E make_directory "${EVERSCORE_FRAMEWORKS}"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${NDI_SDK_DIR}/lib/macOS/libndi.dylib" "${EVERSCORE_FRAMEWORKS}/"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${NDI_SDK_DIR}/lib/macOS/libndi_licenses.txt" "${EVERSCORE_RESOURCES}/"
            VERBATIM)
    endif()
    # Resources land after the linker's signature, so the bundle is signed
    # again once complete (cmake/sign_macos.cmake). Ad hoc by default; set
    # EVERSCORE_SIGN_IDENTITY to a "Developer ID Application: ..." identity
    # for builds that go to other Macs (./build.sh --sign auto).
    set(EVERSCORE_SIGN_IDENTITY "-" CACHE STRING "codesign identity; - signs ad hoc")
    add_custom_command(TARGET everscore_bundle POST_BUILD
        COMMAND ${CMAKE_COMMAND} -DBUNDLE=$<TARGET_BUNDLE_DIR:everscore> "-DIDENTITY=${EVERSCORE_SIGN_IDENTITY}"
                -DENTITLEMENTS=${CMAKE_SOURCE_DIR}/cmake/everscore.entitlements
                -P ${CMAKE_SOURCE_DIR}/cmake/sign_macos.cmake
        VERBATIM)
else()
    enable_language(RC)
    configure_file(cmake/everscore.rc "${CMAKE_BINARY_DIR}/everscore.rc" @ONLY)
    target_sources(everscore PRIVATE "${CMAKE_BINARY_DIR}/everscore.rc")
    # Authenticode signing, when a certificate is given (./build.sh
    # --win-cert cert.pfx). Needs osslsigncode on the build machine; the
    # password comes from EVERSCORE_WIN_CERT_PASSWORD at build time.
    set(EVERSCORE_WIN_CERT "" CACHE FILEPATH "PKCS#12 code-signing certificate for Windows builds")
    if(EVERSCORE_WIN_CERT)
        find_program(OSSLSIGNCODE osslsigncode REQUIRED)
        foreach(_t everscore everscore_probe)
            add_custom_command(TARGET ${_t} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -DFILE=$<TARGET_FILE:${_t}> -DCERT=${EVERSCORE_WIN_CERT}
                        -DTOOL=${OSSLSIGNCODE} -P ${CMAKE_SOURCE_DIR}/cmake/sign_windows.cmake
                VERBATIM)
        endforeach()
    endif()
    add_custom_command(TARGET everscore POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different "${CMAKE_SOURCE_DIR}/media" "$<TARGET_FILE_DIR:everscore>/media"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_SOURCE_DIR}/LICENSE" "${CMAKE_SOURCE_DIR}/THIRD_PARTY_NOTICES.md"
                "$<TARGET_FILE_DIR:everscore>/"
        VERBATIM)
endif()

# ---------------------------------------------------------------------------
# Tests
# ---------------------------------------------------------------------------
include(CTest)
if(BUILD_TESTING)
    foreach(name daktronics json game_packet settings udp session)
        add_executable(test_${name} tests/test_${name}.cpp)
        target_include_directories(test_${name} PRIVATE tests)
        target_link_libraries(test_${name} PRIVATE everscore_core)
        add_test(NAME ${name} COMMAND test_${name})
    endforeach()
endif()

# Small hardware probe: lists serial ports and, given a device, dumps parsed
# console state. For checking an adapter at the scorer's table.
add_executable(everscore_probe tools/probe.cpp)
target_link_libraries(everscore_probe PRIVATE everscore_core)
if(APPLE)
    # Signed like the app, so it runs from the distributed package too.
    add_custom_command(TARGET everscore_probe POST_BUILD
        COMMAND codesign --force --sign "${EVERSCORE_SIGN_IDENTITY}"
                $<$<NOT:$<STREQUAL:${EVERSCORE_SIGN_IDENTITY},->>:--options> $<$<NOT:$<STREQUAL:${EVERSCORE_SIGN_IDENTITY},->>:runtime>
                $<$<NOT:$<STREQUAL:${EVERSCORE_SIGN_IDENTITY},->>:--timestamp>
                $<TARGET_FILE:everscore_probe>
        COMMAND_EXPAND_LISTS
        VERBATIM)
endif()

# ---------------------------------------------------------------------------
# Release archives for validation and distribution:
#   cmake --build <dir> --target package
# macOS:   everscore-<version>-macos.zip       (everscore.app + tools + checklist)
# Windows: everscore-<version>-windows-x64.zip (everscore\ folder + checklist)
# ---------------------------------------------------------------------------
set(EVERSCORE_PACKAGE_DIR "${CMAKE_BINARY_DIR}/package")
file(MAKE_DIRECTORY "${EVERSCORE_PACKAGE_DIR}")
if(APPLE)
    set(_stage "${EVERSCORE_PACKAGE_DIR}/everscore-${PROJECT_VERSION}-macos")
    add_custom_target(package
        COMMAND ${CMAKE_COMMAND} -E rm -rf "${_stage}" "${_stage}.zip"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${_stage}"
        # ditto keeps the bundle's signature and symlinks intact.
        COMMAND ditto "$<TARGET_BUNDLE_DIR:everscore>" "${_stage}/everscore.app"
        COMMAND ${CMAKE_COMMAND} -E copy "$<TARGET_FILE:everscore_probe>" "${CMAKE_SOURCE_DIR}/tools/clock_timing.py"
                "${CMAKE_SOURCE_DIR}/docs/VALIDATION.md" "${_stage}/"
        # No AppleDouble "._" files: drop extended attributes from the copies
        # and leave resource forks out of the archive.
        COMMAND xattr -cr "${_stage}"
        COMMAND ditto -c -k --norsrc --noextattr --keepParent "${_stage}" "${_stage}.zip"
        COMMAND ${CMAKE_COMMAND} -E echo "package: ${_stage}.zip"
        DEPENDS everscore_bundle everscore_probe
        VERBATIM)
else()
    set(_stage "${EVERSCORE_PACKAGE_DIR}/everscore")
    set(_zip "${EVERSCORE_PACKAGE_DIR}/everscore-${PROJECT_VERSION}-windows-x64.zip")
    add_custom_target(package
        COMMAND ${CMAKE_COMMAND} -E rm -rf "${_stage}" "${_zip}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${_stage}"
        COMMAND ${CMAKE_COMMAND} -E copy "$<TARGET_FILE:everscore>" "$<TARGET_FILE:everscore_probe>"
                "${CMAKE_SOURCE_DIR}/LICENSE" "${CMAKE_SOURCE_DIR}/THIRD_PARTY_NOTICES.md"
                "${CMAKE_SOURCE_DIR}/docs/VALIDATION.md" "${_stage}/"
        COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/media" "${_stage}/media"
        COMMAND ${CMAKE_COMMAND} -E tar cf "${_zip}" --format=zip everscore
        COMMAND ${CMAKE_COMMAND} -E echo "package: ${_zip}"
        WORKING_DIRECTORY "${EVERSCORE_PACKAGE_DIR}"
        DEPENDS everscore everscore_probe
        VERBATIM)
endif()
