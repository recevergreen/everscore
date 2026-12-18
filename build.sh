#!/bin/bash
# build.sh - build, test, sign and package the native everscore.
#
#   ./build.sh                      macOS release build + tests (signed ad hoc)
#   ./build.sh windows              Windows x64 build (cross-compiled with llvm-mingw)
#   ./build.sh all                  both
#
# Options:
#   --package                       also make the release .zip(s) (see docs/VALIDATION.md)
#   --sign IDENTITY | --sign auto   macOS: sign with this codesigning identity instead
#                                   of ad hoc; "auto" picks the first
#                                   "Developer ID Application" in the keychain
#   --notarize PROFILE              macOS: notarize the package with Apple and staple
#                                   the app (implies --package; needs --sign). PROFILE is
#                                   a notarytool keychain profile, created once with
#                                   xcrun notarytool store-credentials PROFILE
#   --win-cert FILE.pfx             Windows: Authenticode-sign the .exe files (needs
#                                   osslsigncode; password in EVERSCORE_WIN_CERT_PASSWORD)
#   --debug                         debug build instead of release
#
# Output: out-rel/ (macOS), out-win/ (Windows); packages in <dir>/package/.
# The Python app's PyInstaller build is separate (everscore.spec).

set -euo pipefail
cd "$(dirname "$0")"

PLATFORMS=()
PACKAGE=0
SIGN="-"
NOTARIZE=""
WIN_CERT=""
BUILD_TYPE=Release

while [ $# -gt 0 ]; do
    case "$1" in
        mac|macos) PLATFORMS+=(macos) ;;
        windows|win) PLATFORMS+=(windows) ;;
        all) PLATFORMS+=(macos windows) ;;
        --package) PACKAGE=1 ;;
        --sign) SIGN="${2:?--sign needs an identity or auto}"; shift ;;
        --notarize) NOTARIZE="${2:?--notarize needs a keychain profile}"; PACKAGE=1; shift ;;
        --win-cert) WIN_CERT="$(cd "$(dirname "${2:?--win-cert needs a .pfx}")" && pwd)/$(basename "$2")"; shift ;;
        --debug) BUILD_TYPE=Debug ;;
        -h|--help) sed -n '2,24p' "$0"; exit 0 ;;
        *) echo "unknown argument: $1 (see ./build.sh --help)"; exit 2 ;;
    esac
    shift
done
[ ${#PLATFORMS[@]} -eq 0 ] && PLATFORMS=(macos)

if [ "$SIGN" = "auto" ]; then
    SIGN="$(security find-identity -v -p codesigning | sed -n 's/.*"\(Developer ID Application: .*\)"/\1/p' | head -1)"
    if [ -z "$SIGN" ]; then
        echo "ERROR: no Developer ID Application identity in the keychain"
        exit 1
    fi
fi
if [ -n "$NOTARIZE" ] && [ "$SIGN" = "-" ]; then
    echo "ERROR: --notarize needs --sign (Apple won't notarize ad hoc signatures)"
    exit 1
fi

VERSION="$(sed -n 's/^project(everscore VERSION \([0-9.]*\).*/\1/p' CMakeLists.txt)"

build_macos() {
    echo "== macOS ($BUILD_TYPE, signing: $([ "$SIGN" = "-" ] && echo "ad hoc" || echo "$SIGN"))"
    vendor/build_deps.sh macos
    cmake -S . -B out-rel -G Ninja -DCMAKE_BUILD_TYPE="$BUILD_TYPE" -DEVERSCORE_SIGN_IDENTITY="$SIGN" >/dev/null
    cmake --build out-rel
    ctest --test-dir out-rel --output-on-failure
    codesign --verify --deep --strict out-rel/everscore.app
    if [ "$PACKAGE" = 1 ]; then
        cmake --build out-rel --target package
    fi
    if [ -n "$NOTARIZE" ]; then
        local zip="out-rel/package/everscore-${VERSION}-macos.zip"
        echo "== notarizing $zip (this uploads it to Apple)"
        xcrun notarytool submit "$zip" --keychain-profile "$NOTARIZE" --wait
        xcrun stapler staple out-rel/everscore.app
        # Re-package so the zip carries the stapled ticket.
        cmake --build out-rel --target package
        spctl --assess --type execute --verbose out-rel/everscore.app
    fi
}

build_windows() {
    echo "== Windows x64 ($BUILD_TYPE$([ -n "$WIN_CERT" ] && echo ", signed with $WIN_CERT"))"
    vendor/build_deps.sh windows-x64
    cmake -S . -B out-win -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/llvm-mingw.cmake -DLLVM_MINGW_ARCH=x86_64 \
        -DCMAKE_BUILD_TYPE="$BUILD_TYPE" -DEVERSCORE_WIN_CERT="$WIN_CERT" >/dev/null
    cmake --build out-win
    # Tests are Windows executables; they run on the PC, not here.
    if [ "$PACKAGE" = 1 ]; then
        cmake --build out-win --target package
    fi
}

for p in "${PLATFORMS[@]}"; do
    case "$p" in
        macos) build_macos ;;
        windows) build_windows ;;
    esac
done

echo "== done"
for p in "${PLATFORMS[@]}"; do
    case "$p" in
        macos) echo "   macOS:   out-rel/everscore.app$([ "$PACKAGE" = 1 ] && echo "  +  out-rel/package/everscore-${VERSION}-macos.zip")" ;;
        windows) echo "   Windows: out-win/everscore.exe$([ "$PACKAGE" = 1 ] && echo "  +  out-win/package/everscore-${VERSION}-windows-x64.zip")" ;;
    esac
done
