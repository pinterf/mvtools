# ---------------------------------------------------------------------------
#  CMake toolchain: macOS (arm64 or x86_64), cross-compiled on Windows
#
#  The same toolchain as the AviSynth+ macOS build (avisynth-build-win/toolchains/clang-macos.cmake,
#  docs: contributing/cross_macos.rst, which also tells how to get the SDK and the linker):
#  - compiler: the clang of llvm-mingw (it has the Darwin target built in);
#  - linker: lld's Mach-O flavour, as ld64.lld (a hard link to llvm-mingw's ld.lld.exe under that
#    name, next to the DLLs it needs; lld picks the flavour from its file name);
#  - system headers, the C++ library headers and .tbd stubs: Apple's MacOSX.sdk (not redistributable,
#    extracted from "Command Line Tools for Xcode").
#
#  One architecture per build: the SIMD choice (NEON or Intel SSE2/AVX2/AVX-512) is made once for the
#  whole build. build_macos.bat builds both and joins them into universal dylibs (scripts/macho_lipo.py).
#  Compiles and links only: running needs a Mac.
#
#  Variables (cache or environment):
#    MVTOOLS_MACOS_ARCH  arm64 (default) or x86_64
#    MVTOOLS_MACOS_MIN   deployment target (default 11.0 for arm64, 10.15 for x86_64, as AviSynth+)
#    LLVM_MINGW_ROOT     llvm-mingw folder         (default C:/avsplus_build_deps/llvm-mingw-20261020-ucrt-x86_64)
#    MACOS_SDK           the extracted MacOSX.sdk  (default C:/avsplus_build_deps/MacOSX27.2.sdk)
#    MACOS_LD            lld as ld64.lld           (default C:/avsplus_build_deps/macos-ld/ld64.lld.exe)
# ---------------------------------------------------------------------------

foreach(_var MVTOOLS_MACOS_ARCH MVTOOLS_MACOS_MIN LLVM_MINGW_ROOT MACOS_SDK MACOS_LD)
  if(NOT ${_var} AND DEFINED ENV{${_var}})
    set(${_var} "$ENV{${_var}}")
  endif()
endforeach()
if(NOT MVTOOLS_MACOS_ARCH)
  set(MVTOOLS_MACOS_ARCH "arm64")
endif()
if(NOT LLVM_MINGW_ROOT)
  set(LLVM_MINGW_ROOT "C:/avsplus_build_deps/llvm-mingw-20261020-ucrt-x86_64")
endif()
if(NOT MACOS_SDK)
  set(MACOS_SDK "C:/avsplus_build_deps/MacOSX27.2.sdk")
endif()
if(NOT MACOS_LD)
  set(MACOS_LD "C:/avsplus_build_deps/macos-ld/ld64.lld.exe")
endif()
# Windows paths (C:\...): forward slashes, else the backslashes end up as escapes
file(TO_CMAKE_PATH "${LLVM_MINGW_ROOT}" LLVM_MINGW_ROOT)
file(TO_CMAKE_PATH "${MACOS_SDK}" MACOS_SDK)
file(TO_CMAKE_PATH "${MACOS_LD}" MACOS_LD)

if(MVTOOLS_MACOS_ARCH STREQUAL "arm64")
  set(_min "11.0")    # the first macOS on Apple silicon
elseif(MVTOOLS_MACOS_ARCH STREQUAL "x86_64")
  set(_min "10.15")   # the oldest macOS with std::filesystem; AviSynth+ needs the same
else()
  message(FATAL_ERROR "MVTOOLS_MACOS_ARCH must be arm64 or x86_64, not '${MVTOOLS_MACOS_ARCH}'")
endif()
if(NOT MVTOOLS_MACOS_MIN)
  set(MVTOOLS_MACOS_MIN "${_min}")
endif()

set(MVTOOLS_MACOS_ARCH "${MVTOOLS_MACOS_ARCH}" CACHE STRING "Target architecture: arm64 or x86_64")
set(MVTOOLS_MACOS_MIN "${MVTOOLS_MACOS_MIN}" CACHE STRING "Oldest macOS version to run on (deployment target)")
set(LLVM_MINGW_ROOT "${LLVM_MINGW_ROOT}" CACHE PATH "Root directory of the llvm-mingw installation (its clang is used)")
set(MACOS_SDK "${MACOS_SDK}" CACHE PATH "The extracted MacOSX.sdk")
set(MACOS_LD "${MACOS_LD}" CACHE FILEPATH "lld as ld64.lld (Mach-O linker)")

# the try_compile projects re-read this file without the cache of the outer project
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES MVTOOLS_MACOS_ARCH MVTOOLS_MACOS_MIN LLVM_MINGW_ROOT MACOS_SDK MACOS_LD)

set(_bin "${LLVM_MINGW_ROOT}/bin")
foreach(_need "${_bin}/clang.exe" "${_bin}/clang++.exe" "${_bin}/llvm-ar.exe"
              "${MACOS_SDK}/SDKSettings.json" "${MACOS_LD}")
  if(NOT EXISTS "${_need}")
    message(FATAL_ERROR "macOS cross toolchain: missing '${_need}' (see the comment in this file)")
  endif()
endforeach()

set(CMAKE_SYSTEM_NAME Darwin)
# the target CPU: the root CMakeLists.txt picks NEON or Intel SIMD from it
set(CMAKE_SYSTEM_PROCESSOR ${MVTOOLS_MACOS_ARCH})

set(_target "${MVTOOLS_MACOS_ARCH}-apple-macos${MVTOOLS_MACOS_MIN}")
set(CMAKE_C_COMPILER   "${_bin}/clang.exe")
set(CMAKE_CXX_COMPILER "${_bin}/clang++.exe")
set(CMAKE_C_COMPILER_TARGET   ${_target})
set(CMAKE_CXX_COMPILER_TARGET ${_target})
set(CMAKE_AR     "${_bin}/llvm-ar.exe"     CACHE FILEPATH "")
set(CMAKE_RANLIB "${_bin}/llvm-ranlib.exe" CACHE FILEPATH "")
set(CMAKE_STRIP  "${_bin}/llvm-strip.exe"  CACHE FILEPATH "")

set(CMAKE_OSX_SYSROOT "${MACOS_SDK}" CACHE PATH "")
set(CMAKE_OSX_DEPLOYMENT_TARGET "${MVTOOLS_MACOS_MIN}" CACHE STRING "")
set(CMAKE_OSX_ARCHITECTURES "${MVTOOLS_MACOS_ARCH}" CACHE STRING "")

# The C++ library headers of the SDK, not llvm-mingw's own libc++ headers next to clang (configured for
# mingw, without Apple's availability markup: they call libc++.dylib functions that older macOS lacks,
# such a call jumps to address 0 on the Mac). On macOS the C++ library is the system's libc++.dylib, the
# one AviSynth+ uses: the plugins talk to it through the C++ interface.
# Joined form, one argument: CMake de-duplicates compile options one by one.
add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:-stdlib++-isystem${MACOS_SDK}/usr/include/c++/v1>")

get_filename_component(_ld_dir "${MACOS_LD}" DIRECTORY)
# CMake's Darwin setup wants install_name_tool. llvm-objcopy is llvm-install-name-tool when started under
# that name: AviSynth+'s setup has a hard link install_name_tool.exe next to ld64.lld.
if(EXISTS "${_ld_dir}/install_name_tool.exe")
  set(CMAKE_INSTALL_NAME_TOOL "${_ld_dir}/install_name_tool.exe" CACHE FILEPATH "")
else()
  set(CMAKE_INSTALL_NAME_TOOL "${_bin}/llvm-objcopy.exe" CACHE FILEPATH "")
endif()

# -fuse-ld=lld: the driver passes the lld style options (-platform_version, -arch);
# -B: it finds ld64.lld in that folder (--ld-path alone would make it assume an old ld64)
set(CMAKE_EXE_LINKER_FLAGS_INIT    "-fuse-ld=lld -B${_ld_dir}/")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "-fuse-ld=lld -B${_ld_dir}/")
set(CMAKE_MODULE_LINKER_FLAGS_INIT "-fuse-ld=lld -B${_ld_dir}/")

# The plugin folder of AviSynth+ on macOS is <prefix>/lib/avisynth; CMake's default prefix on a Windows
# host would be "C:/Program Files (x86)/...", /usr/local is what the AviSynth+ macOS packages use.
set(CMAKE_INSTALL_PREFIX "/usr/local" CACHE PATH "Install prefix on the Mac")

# install names: "@rpath/", not the "@rpath\" the generator writes on a Windows host
set(CMAKE_USER_MAKE_RULES_OVERRIDE "${CMAKE_CURRENT_LIST_DIR}/clang-macos-rules.cmake")

list(APPEND CMAKE_FIND_ROOT_PATH "${MACOS_SDK}")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
