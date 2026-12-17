# Visual Studio 2019 is supported from CMake 3.14.1
# Tested generators:
# "MinGW Makefiles": MSYS2/Mingw32 GCC 8.3 build
# "Visual Studio 16 2019" optional platform generator Win32 and x64
# "Visual Studio 16 2019" + LLVM 8.0 (clang) optional platform generator Win32 and x64
CMAKE_MINIMUM_REQUIRED( VERSION 3.8.2...3.31 )

set(PluginName "MvTools2")

if (NOT WIN32)
  string(TOLOWER "${PluginName}" PluginName)
endif()

set(ProjectName "${PluginName}")
project(${ProjectName} LANGUAGES CXX)

Include("Files.cmake")

# AVX-512 as in AviSynth+: INTEL_INTRINSICS_AVX512 only for x64 builds with a compiler supporting it
# (MSVC 2019 16.2 (19.22) or newer, GCC / Clang 9.0 or newer). Otherwise the *_avx512.cpp, *_avx512b.cpp files
# are left out; their dispatch is guarded by INTEL_INTRINSICS_AVX512.
set(DEFINE_AVX512 FALSE)
if(ENABLE_INTEL_SIMD AND CMAKE_SIZEOF_VOID_P EQUAL 8)
  if(MSVC AND NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang|Intel") # native MSVC
    if(CMAKE_CXX_COMPILER_VERSION VERSION_GREATER_EQUAL 19.22)
      set(DEFINE_AVX512 TRUE)
    endif()
  elseif(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    if(CMAKE_CXX_COMPILER_VERSION VERSION_GREATER_EQUAL 9.0)
      set(DEFINE_AVX512 TRUE)
    endif()
  else() # Intel and other modern compilers
    set(DEFINE_AVX512 TRUE)
  endif()
  if(NOT DEFINE_AVX512)
    message(STATUS "Disabling AVX-512: ${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION} is too old")
  endif()
endif()
if(NOT DEFINE_AVX512)
  list(FILTER MvTools2_Sources EXCLUDE REGEX ".*_avx512b?\\.(cpp|hpp|h)$")
endif()

add_library(${PluginName} SHARED ${MvTools2_Sources})
if(DEFINE_AVX512)
  target_compile_definitions(${PluginName} PRIVATE INTEL_INTRINSICS_AVX512)
endif()

set_target_properties(${PluginName} PROPERTIES "OUTPUT_NAME" "${PluginName}")
if (MINGW)
  set_target_properties(${PluginName} PROPERTIES PREFIX "")
  set_target_properties(${PluginName} PROPERTIES IMPORT_PREFIX "")
endif()

# version resource
if (WIN32)
  enable_language(RC)
  target_sources(${PluginName} PRIVATE "mvtools.rc")
endif()

if(ENABLE_INTEL_SIMD)
  # SSE2 base, the SSE4.1/AVX/AVX2 code is in the *_sse41/_avx/_avx2 files or has target attributes
  set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -DINTEL_INTRINSICS")
endif()

# Automatically group source files according to directory structure
foreach(FILE ${MvTools2_Sources}) 
  get_filename_component(PARENT_DIR "${FILE}" PATH)

  string(REGEX REPLACE "(\\./)" "" GROUP "${PARENT_DIR}")
  string(REPLACE "/" "\\" GROUP "${GROUP}")

  # group into "Source Files" and "Header Files"
  if ("${FILE}" MATCHES ".*\\.cpp")
    set(GROUP "Source Files\\${GROUP}")
  elseif("${FILE}" MATCHES ".*\\.h")
    set(GROUP "Header Files\\${GROUP}")
  endif()

  source_group("${GROUP}" FILES "${FILE}")
endforeach()

if (MSVC_IDE)
  IF(CLANG_IN_VS STREQUAL "1")
      # special SSSE3 option for source files with *_ssse3.cpp pattern
      file(GLOB_RECURSE SRCS_SSSE3 "*_ssse3.cpp")
      set_source_files_properties(${SRCS_SSSE3} PROPERTIES COMPILE_FLAGS " -mssse3 ")

      # special SSE4.1 option for source files with *_sse41.cpp pattern
      file(GLOB_RECURSE SRCS_SSE41 "*_sse41.cpp")
      set_source_files_properties(${SRCS_SSE41} PROPERTIES COMPILE_FLAGS " -msse4.1 ")

      # special AVX option for source files with *_avx.cpp pattern
      file(GLOB_RECURSE SRCS_AVX "*_avx.cpp")
      set_source_files_properties(${SRCS_AVX} PROPERTIES COMPILE_FLAGS " -mavx ")

      # special AVX2 option for source files with *_avx2.cpp pattern
      file(GLOB_RECURSE SRCS_AVX2 "*_avx2.cpp")
      set_source_files_properties(${SRCS_AVX2} PROPERTIES COMPILE_FLAGS " -mavx2 -mfma ")

      # AVX-512 as in AviSynth+: *_avx512.cpp = "FAST" (dispatched on CPUF_AVX512_FAST), *_avx512b.cpp = "BASE"
      # (F, CD, BW, DQ, VL; dispatched on CPUF_AVX512_BASE)
      file(GLOB_RECURSE SRCS_AVX512 "*_avx512.cpp")
      set_source_files_properties(${SRCS_AVX512} PROPERTIES COMPILE_FLAGS " -mfma -mbmi2 -mavx512f -mavx512cd -mavx512bw -mavx512dq -mavx512vl -mavx512vnni -mavx512vbmi -mavx512vbmi2 -mavx512bitalg -mavx512vpopcntdq ")
      file(GLOB_RECURSE SRCS_AVX512B "*_avx512b.cpp")
      set_source_files_properties(${SRCS_AVX512B} PROPERTIES COMPILE_FLAGS " -mfma -mbmi2 -mavx512f -mavx512cd -mavx512bw -mavx512dq -mavx512vl ")
  ELSE()
      # special AVX option for source files with *_avx.cpp pattern
      file(GLOB_RECURSE SRCS_AVX "*_avx.cpp")
      set_source_files_properties(${SRCS_AVX} PROPERTIES COMPILE_FLAGS " /arch:AVX ")

      # special AVX2 option for source files with *_avx2.cpp pattern
      file(GLOB_RECURSE SRCS_AVX2 "*_avx2.cpp")
      set_source_files_properties(${SRCS_AVX2} PROPERTIES COMPILE_FLAGS " /arch:AVX2 ")

      # AVX-512 FAST (*_avx512.cpp) and BASE (*_avx512b.cpp): MSVC has one option for both
      file(GLOB_RECURSE SRCS_AVX512 "*_avx512.cpp" "*_avx512b.cpp")
      set_source_files_properties(${SRCS_AVX512} PROPERTIES COMPILE_FLAGS " /arch:AVX512 ")
  ENDIF()
elseif(ENABLE_NEON_SIMD)
  # NEON baseline (ASIMD) for source files with *_neon.cpp pattern
  file(GLOB_RECURSE SRCS_NEON "*_neon.cpp")
  set_source_files_properties(${SRCS_NEON} PROPERTIES COMPILE_FLAGS " -march=armv8-a ")
elseif(ENABLE_INTEL_SIMD)
  # special SSSE3 option for source files with *_ssse3.cpp pattern
  file(GLOB_RECURSE SRCS_SSSE3 "*_ssse3.cpp")
  set_source_files_properties(${SRCS_SSSE3} PROPERTIES COMPILE_FLAGS " -mssse3 ")

  # special SSE4.1 option for source files with *_sse41.cpp pattern
  file(GLOB_RECURSE SRCS_SSE41 "*_sse41.cpp")
  set_source_files_properties(${SRCS_SSE41} PROPERTIES COMPILE_FLAGS " -msse4.1 ")

  # special AVX option for source files with *_avx.cpp pattern
  file(GLOB_RECURSE SRCS_AVX "*_avx.cpp")
  set_source_files_properties(${SRCS_AVX} PROPERTIES COMPILE_FLAGS " -mavx ")

  # special AVX2 option for source files with *_avx2.cpp pattern
  file(GLOB_RECURSE SRCS_AVX2 "*_avx2.cpp")
  set_source_files_properties(${SRCS_AVX2} PROPERTIES COMPILE_FLAGS " -mavx2 -mfma ")

  # AVX-512 as in AviSynth+: *_avx512.cpp = "FAST" (dispatched on CPUF_AVX512_FAST), *_avx512b.cpp = "BASE"
  # (F, CD, BW, DQ, VL; dispatched on CPUF_AVX512_BASE)
  file(GLOB_RECURSE SRCS_AVX512 "*_avx512.cpp")
  set_source_files_properties(${SRCS_AVX512} PROPERTIES COMPILE_FLAGS " -mfma -mbmi2 -mavx512f -mavx512cd -mavx512bw -mavx512dq -mavx512vl -mavx512vnni -mavx512vbmi -mavx512vbmi2 -mavx512bitalg -mavx512vpopcntdq ")
  file(GLOB_RECURSE SRCS_AVX512B "*_avx512b.cpp")
  set_source_files_properties(${SRCS_AVX512B} PROPERTIES COMPILE_FLAGS " -mfma -mbmi2 -mavx512f -mavx512cd -mavx512bw -mavx512dq -mavx512vl ")
endif()

# The flow interpolation kernels, the vector / mask upsizer and the masks (occlusion, SAD, MMask): no fused
# multiply-add on any platform, so the results are the same on x86 and aarch64 (see MaskFun.hpp,
# SimpleResize.cpp). A file option, not a pragma: Clang with -ffp-contract=fast (aarch64) ignores the pragma.
if(NOT MSVC)
  set_property(SOURCE MaskFun.cpp MaskFun_flow.cpp MaskFun_neon.cpp SimpleResize.cpp SimpleResize_neon.cpp MVMask.cpp
    APPEND PROPERTY COMPILE_OPTIONS -ffp-contract=off)
endif()


# Specify include directories
target_include_directories(${ProjectName} PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
#dedicated include dir for avisynth.h
target_include_directories(${ProjectName} PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)

# Windows DLL dependencies 
if (MSVC OR MINGW)
  target_link_libraries(${ProjectName} "uuid" "winmm" "vfw32" "msacm32" "gdi32" "user32" "advapi32" "ole32" "imagehlp")
else()
  target_link_libraries(${ProjectName} "dl")
  # "pthread"  "dl"
endif()

include(GNUInstallDirs)

INSTALL(TARGETS ${ProjectName}
        LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}/avisynth")
