# LLVM-MinGW cross toolchain for this project's 32-bit Windows targets.
#
# Usage (from a Windows shell with CMake + Ninja/Makefiles):
#   cmake -S . -B build-llvm -DCMAKE_TOOLCHAIN_FILE=cmake/toolchain-llvm-mingw.cmake -G Ninja
# Optional overrides:
#   -DLLVM_MINGW_BIN=D:/Tools/llvm-mingw/bin   (default)
#   -DLLVM_MINGW_ARCH=x86_64                   (default i686; x86_64 is
#                                               testing-only, Tech2Win needs i686)
#
# The prefixed i686/x86_64 clang drivers already default to the right
# windows-gnu triple, so no --target flags are needed. ld.lld (via the
# clang driver) does not auto-link GCC's default-manifest.o, so the
# theming manifest .rc files are included for Clang builds in
# CMakeLists.txt (see VIRTUALVEHICLE_RC & friends).

set(CMAKE_SYSTEM_NAME Windows)

set(LLVM_MINGW_ARCH "i686" CACHE STRING "LLVM-MinGW target arch (i686 or x86_64)")
set(LLVM_MINGW_BIN "D:/Tools/llvm-mingw/bin" CACHE PATH "LLVM-MinGW bin directory")
set(_llvm_triple "${LLVM_MINGW_ARCH}-w64-mingw32")

set(CMAKE_C_COMPILER   "${LLVM_MINGW_BIN}/${_llvm_triple}-clang.exe"   CACHE FILEPATH "" FORCE)
set(CMAKE_CXX_COMPILER "${LLVM_MINGW_BIN}/${_llvm_triple}-clang++.exe" CACHE FILEPATH "" FORCE)
set(CMAKE_RC_COMPILER  "${LLVM_MINGW_BIN}/${_llvm_triple}-windres.exe" CACHE FILEPATH "" FORCE)
set(CMAKE_FIND_ROOT_PATH "${LLVM_MINGW_BIN}/..")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)

# Configure-time compiler checks must not try to run 32-bit binaries as a
# gate for cross builds on 64-bit hosts (they run fine, but keep it simple).
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

# Statically link libc++/libunwind for every target (parity with the
# Makefile's -static LDFLAGS): without this, exes import libc++.dll and
# need the i686 runtime DLLs beside them to run.
add_link_options(-stdlib=libc++ -static)
