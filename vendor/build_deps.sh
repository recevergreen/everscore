#!/bin/bash
# build_deps.sh - Build everscore's native dependencies from pinned sources.
#
#   vendor/build_deps.sh macos          universal (arm64 + x86_64) static libs
#   vendor/build_deps.sh windows-x64    cross-compiled with llvm-mingw
#   vendor/build_deps.sh <target> --clean
#
# Builds, all static so the app is one self-contained binary:
#   SDL3, SDL3_image (stb PNG/JPG + SVG only), FreeType (no PNG/zlib/brotli),
#   HarfBuzz (FreeType only), SDL3_ttf.
#
# Output: vendor/<target>/{include,lib,lib/cmake}. CMakeLists.txt points
# find_package at it. Tarballs are cached in vendor/.cache and checked against
# the SHA-256 below before use. Rerunning is a no-op unless this script changed.
#
# Windows needs llvm-mingw (github.com/mstorsjo/llvm-mingw, ucrt build) at
# $LLVM_MINGW or ~/Code/llvm-mingw.

set -euo pipefail

TARGET="${1:-}"
case "${TARGET}" in
    macos|windows-x64) ;;
    *) echo "usage: $0 macos|windows-x64 [--clean]"; exit 2 ;;
esac

SDL_VERSION="3.4.18"
SDL_SHA256="9c75cf16330322c217dedd2e0609f1124f1b54b8633e763467b4684d0f4334a3"
IMG_VERSION="3.4.4"
IMG_SHA256="29751304a13d25ac513f24305fa25b06a6edd9607718c90129b8350d35fc5573"
FT_VERSION="2.15.0"
FT_SHA256="93cd47eb719c325107f2d3cf087d06299e944c3b48a40b55537302304dea1dd5"
HB_VERSION="14.6.0"
HB_SHA256="d07a007327277708a2a73ae437887cdbaf282937f6d03ca5467723e9099af586"
TTF_VERSION="3.2.2"
TTF_SHA256="63547d58d0185c833213885b635a2c0548201cc8f301e6587c0be1a67e1e045d"

# Oldest macOS everscore runs on. SDL3 itself supports back to 10.13.
export MACOSX_DEPLOYMENT_TARGET="${MACOSX_DEPLOYMENT_TARGET:-12.0}"

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
ROOT_DIR="$(cd "${SCRIPT_DIR}/.." && pwd)"
PREFIX="${SCRIPT_DIR}/${TARGET}"
CACHE_DIR="${SCRIPT_DIR}/.cache"
BUILD_DIR="${SCRIPT_DIR}/.build/${TARGET}"
STAMP="${PREFIX}/.everscore-deps-stamp"

if [ "${2:-}" = "--clean" ]; then
    echo "removing ${PREFIX} and ${BUILD_DIR}"
    rm -rf "${PREFIX}" "${BUILD_DIR}"
    exit 0
fi

STAMP_VALUE="$(shasum -a 256 "$0" | cut -c1-16)-${MACOSX_DEPLOYMENT_TARGET}"
if [ -f "${STAMP}" ] && [ "$(cat "${STAMP}")" = "${STAMP_VALUE}" ]; then
    echo "dependencies for ${TARGET} already built at ${PREFIX}"
    exit 0
fi

JOBS="$(sysctl -n hw.ncpu 2>/dev/null || nproc)"

COMMON=(
    -G Ninja
    -DCMAKE_BUILD_TYPE=Release
    -DCMAKE_INSTALL_PREFIX="${PREFIX}"
    -DCMAKE_PREFIX_PATH="${PREFIX}"
    -DCMAKE_FIND_PACKAGE_PREFER_CONFIG=ON
    -DBUILD_SHARED_LIBS=OFF
    -DCMAKE_POSITION_INDEPENDENT_CODE=ON
)
if [ "${TARGET}" = "macos" ]; then
    COMMON+=(
        -DCMAKE_OSX_ARCHITECTURES="arm64;x86_64"
        -DCMAKE_OSX_DEPLOYMENT_TARGET="${MACOSX_DEPLOYMENT_TARGET}"
    )
else
    LLVM_MINGW="${LLVM_MINGW:-${HOME}/Code/llvm-mingw}"
    if [ ! -x "${LLVM_MINGW}/bin/x86_64-w64-mingw32-clang" ]; then
        echo "ERROR: llvm-mingw not found at ${LLVM_MINGW} (set LLVM_MINGW)"
        exit 1
    fi
    COMMON+=(
        -DCMAKE_TOOLCHAIN_FILE="${ROOT_DIR}/cmake/llvm-mingw.cmake"
        -DLLVM_MINGW_ROOT="${LLVM_MINGW}"
        -DLLVM_MINGW_ARCH=x86_64
        # The toolchain restricts find_* to its sysroot; our prefix must be
        # searchable too.
        -DCMAKE_FIND_ROOT_PATH="${LLVM_MINGW}/x86_64-w64-mingw32;${PREFIX}"
    )
fi

fetch() {  # name url sha256
    local file="${CACHE_DIR}/$1"
    mkdir -p "${CACHE_DIR}"
    if [ ! -f "${file}" ]; then
        echo "downloading $1..."
        curl -fL --retry 3 -o "${file}.tmp" "$2"
        mv "${file}.tmp" "${file}"
    fi
    local actual
    actual="$(shasum -a 256 "${file}" | awk '{print $1}')"
    if [ "${actual}" != "$3" ]; then
        echo "ERROR: checksum mismatch for $1"
        echo "  expected $3"
        echo "  actual   ${actual}"
        exit 1
    fi
}

unpack() {  # tarball dirname -> echoes source dir
    local src="${BUILD_DIR}/$2"
    rm -rf "${src}"
    mkdir -p "${BUILD_DIR}"
    tar -xf "${CACHE_DIR}/$1" -C "${BUILD_DIR}"
    echo "${src}"
}

build() {  # srcdir [cmake args...]
    local src="$1"
    shift
    cmake -S "${src}" -B "${src}/build" "${COMMON[@]}" "$@" >"${src}/configure.log" 2>&1 || {
        tail -40 "${src}/configure.log"
        exit 1
    }
    cmake --build "${src}/build" -j"${JOBS}" >"${src}/build.log" 2>&1 || {
        tail -40 "${src}/build.log"
        exit 1
    }
    cmake --install "${src}/build" >/dev/null
}

fetch "SDL3-${SDL_VERSION}.tar.gz" \
    "https://github.com/libsdl-org/SDL/releases/download/release-${SDL_VERSION}/SDL3-${SDL_VERSION}.tar.gz" \
    "${SDL_SHA256}"
fetch "SDL3_image-${IMG_VERSION}.tar.gz" \
    "https://github.com/libsdl-org/SDL_image/releases/download/release-${IMG_VERSION}/SDL3_image-${IMG_VERSION}.tar.gz" \
    "${IMG_SHA256}"
fetch "freetype-${FT_VERSION}.tar.xz" \
    "https://download.savannah.gnu.org/releases/freetype/freetype-${FT_VERSION}.tar.xz" \
    "${FT_SHA256}"
fetch "harfbuzz-${HB_VERSION}.tar.xz" \
    "https://github.com/harfbuzz/harfbuzz/releases/download/${HB_VERSION}/harfbuzz-${HB_VERSION}.tar.xz" \
    "${HB_SHA256}"
fetch "SDL3_ttf-${TTF_VERSION}.tar.gz" \
    "https://github.com/libsdl-org/SDL_ttf/releases/download/release-${TTF_VERSION}/SDL3_ttf-${TTF_VERSION}.tar.gz" \
    "${TTF_SHA256}"

rm -rf "${PREFIX}"
mkdir -p "${PREFIX}/licenses"

echo "[${TARGET}] SDL3 ${SDL_VERSION}"
src="$(unpack "SDL3-${SDL_VERSION}.tar.gz" "SDL3-${SDL_VERSION}")"
build "${src}" -DSDL_SHARED=OFF -DSDL_STATIC=ON -DSDL_TEST_LIBRARY=OFF -DSDL_TESTS=OFF -DSDL_EXAMPLES=OFF
cp "${src}/LICENSE.txt" "${PREFIX}/licenses/SDL3.txt"

echo "[${TARGET}] SDL3_image ${IMG_VERSION}"
src="$(unpack "SDL3_image-${IMG_VERSION}.tar.gz" "SDL3_image-${IMG_VERSION}")"
build "${src}" -DSDL3_DIR="${PREFIX}/lib/cmake/SDL3" \
    -DSDLIMAGE_SAMPLES=OFF -DSDLIMAGE_TESTS=OFF -DSDLIMAGE_VENDORED=OFF -DSDLIMAGE_BACKEND_STB=ON \
    -DSDLIMAGE_BACKEND_IMAGEIO=OFF -DSDLIMAGE_BACKEND_WIC=OFF \
    -DSDLIMAGE_AVIF=OFF -DSDLIMAGE_JXL=OFF -DSDLIMAGE_TIF=OFF -DSDLIMAGE_WEBP=OFF \
    -DSDLIMAGE_SVG=ON -DSDLIMAGE_PNG=ON -DSDLIMAGE_JPG=ON
cp "${src}/LICENSE.txt" "${PREFIX}/licenses/SDL3_image.txt"

echo "[${TARGET}] FreeType ${FT_VERSION}"
src="$(unpack "freetype-${FT_VERSION}.tar.xz" "freetype-${FT_VERSION}")"
build "${src}" -DFT_DISABLE_ZLIB=ON -DFT_DISABLE_BZIP2=ON -DFT_DISABLE_PNG=ON \
    -DFT_DISABLE_BROTLI=ON -DFT_DISABLE_HARFBUZZ=ON -DFT_DISABLE_HVF=ON
cp "${src}/LICENSE.TXT" "${PREFIX}/licenses/FreeType.txt"
cp "${src}/docs/FTL.TXT" "${PREFIX}/licenses/FreeType-FTL.txt"

echo "[${TARGET}] HarfBuzz ${HB_VERSION}"
src="$(unpack "harfbuzz-${HB_VERSION}.tar.xz" "harfbuzz-${HB_VERSION}")"
# FindFreetype is module-mode and misses our prefix under the cross
# toolchain's root-path rules, so name the static lib directly.
build "${src}" -DHB_HAVE_FREETYPE=ON \
    -DFREETYPE_LIBRARY="${PREFIX}/lib/libfreetype.a" \
    -DFREETYPE_INCLUDE_DIR_ft2build="${PREFIX}/include/freetype2" \
    -DFREETYPE_INCLUDE_DIR_freetype2="${PREFIX}/include/freetype2" -DHB_HAVE_GLIB=OFF -DHB_HAVE_GRAPHITE2=OFF -DHB_HAVE_ICU=OFF \
    -DHB_HAVE_CAIRO=OFF -DHB_HAVE_GOBJECT=OFF -DHB_HAVE_INTROSPECTION=OFF -DHB_HAVE_CORETEXT=OFF \
    -DHB_HAVE_DIRECTWRITE=OFF -DHB_HAVE_GDI=OFF -DHB_HAVE_UNISCRIBE=OFF \
    -DHB_BUILD_UTILS=OFF -DHB_BUILD_SUBSET=OFF -DHB_BUILD_RASTER=OFF -DHB_BUILD_VECTOR=OFF -DHB_BUILD_GPU=OFF
cp "${src}/COPYING" "${PREFIX}/licenses/HarfBuzz.txt"

echo "[${TARGET}] SDL3_ttf ${TTF_VERSION}"
src="$(unpack "SDL3_ttf-${TTF_VERSION}.tar.gz" "SDL3_ttf-${TTF_VERSION}")"
build "${src}" -DSDL3_DIR="${PREFIX}/lib/cmake/SDL3" \
    -DSDLTTF_VENDORED=OFF -DSDLTTF_HARFBUZZ=ON -DSDLTTF_PLUTOSVG=OFF -DSDLTTF_SAMPLES=OFF \
    -DSDLTTF_INSTALL=ON
cp "${src}/LICENSE.txt" "${PREFIX}/licenses/SDL3_ttf.txt"

echo "${STAMP_VALUE}" > "${STAMP}"
echo "done: ${PREFIX}"
