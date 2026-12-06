# Cross-compiling for Windows with llvm-mingw (github.com/mstorsjo/llvm-mingw).
#
# One toolchain carries every Windows target, so the architecture is a
# variable rather than a file per target:
#
#   cmake -DCMAKE_TOOLCHAIN_FILE=cmake/llvm-mingw.cmake -DLLVM_MINGW_ARCH=aarch64 ...
#
# LLVM_MINGW_ARCH: aarch64 (Windows on ARM) or x86_64. Defaults to x86_64.
# LLVM_MINGW_ROOT: where the toolchain is, else $LLVM_MINGW, else
#                  ~/Code/llvm-mingw.
#
# The ucrt build, not msvcrt: UCRT is the runtime current Windows ships.

if(NOT LLVM_MINGW_ARCH)
    set(LLVM_MINGW_ARCH x86_64)
endif()
if(NOT LLVM_MINGW_ROOT)
    if(DEFINED ENV{LLVM_MINGW})
        set(LLVM_MINGW_ROOT "$ENV{LLVM_MINGW}")
    else()
        set(LLVM_MINGW_ROOT "$ENV{HOME}/Code/llvm-mingw")
    endif()
endif()
# Try-compiles run in a fresh project that only sees what is forwarded.
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES LLVM_MINGW_ARCH LLVM_MINGW_ROOT)

set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR ${LLVM_MINGW_ARCH})

set(_triple ${LLVM_MINGW_ARCH}-w64-mingw32)
set(CMAKE_C_COMPILER "${LLVM_MINGW_ROOT}/bin/${_triple}-clang")
set(CMAKE_CXX_COMPILER "${LLVM_MINGW_ROOT}/bin/${_triple}-clang++")
set(CMAKE_RC_COMPILER "${LLVM_MINGW_ROOT}/bin/${_triple}-windres")

set(CMAKE_FIND_ROOT_PATH "${LLVM_MINGW_ROOT}/${_triple}")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
