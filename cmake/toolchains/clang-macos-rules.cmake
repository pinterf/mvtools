# ---------------------------------------------------------------------------
#  Link rule override for the Windows-hosted macOS cross build
#  (CMAKE_USER_MAKE_RULES_OVERRIDE of clang-macos.cmake), as in AviSynth+.
#
#  On a Windows host the Ninja generator writes <TARGET_INSTALLNAME_DIR> as a Windows path: "@rpath/"
#  becomes "@rpath\", and the library's own name (LC_ID_DYLIB) would be "@rpath\libmvtools2.dylib".
#  The install name directory is always @rpath/ here (MACOSX_RPATH, CMP0042), so it is written literally.
# ---------------------------------------------------------------------------
foreach(_lang C CXX)
  foreach(_kind SHARED_LIBRARY SHARED_MODULE)
    if(DEFINED CMAKE_${_lang}_CREATE_${_kind})
      string(REPLACE "<TARGET_INSTALLNAME_DIR>" "@rpath/"
             CMAKE_${_lang}_CREATE_${_kind} "${CMAKE_${_lang}_CREATE_${_kind}}")
    endif()
  endforeach()
endforeach()
