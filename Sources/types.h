/*****************************************************************************

        types.h
        Author: Laurent de Soras, 2010

--- Legal stuff ---

This program is free software. It comes without any warranty, to
the extent permitted by applicable law. You can redistribute it
and/or modify it under the terms of the Do What The Fuck You Want
To Public License, Version 2, as published by Sam Hocevar. See
http://sam.zoy.org/wtfpl/COPYING for more details.

*Tab=3***********************************************************************/



#if ! defined (types_HEADER_INCLUDED)
#define	types_HEADER_INCLUDED
#pragma once

#if defined (_MSC_VER)
  #pragma warning (4 : 4250) // "Inherits via dominance."
#endif

#include <stdint.h>

// INTEL_INTRINSICS: the x86 SIMD code is compiled. CMake defines it (ENABLE_INTEL_SIMD),
// the MSVC solution does not: derive it from the target there.
#if defined(_MSC_VER) && !defined(INTEL_INTRINSICS) && !defined(NEON_INTRINSICS) && (defined(_M_IX86) || defined(_M_X64))
#define INTEL_INTRINSICS
#endif

// INTEL_INTRINSICS_AVX512: the AVX-512 code (*_avx512.cpp, *_avx512b.cpp and their dispatch), as in AviSynth+:
// x64 only, with a compiler that supports it. CMake defines it (x64, MSVC 19.22+, GCC / Clang 9+), the files are
// left out otherwise. The MSVC solution: MSVC 2019 16.2 (19.22) or newer, clang-cl; not the XP toolset (v141, 19.16),
// where the files are excluded from the build.
#if defined(_MSC_VER) && defined(INTEL_INTRINSICS) && !defined(INTEL_INTRINSICS_AVX512) && defined(_M_X64) && (_MSC_VER >= 1922 || defined(__clang__))
#define INTEL_INTRINSICS_AVX512
#endif

typedef int sad_t;
typedef int64_t bigsad_t; // 16 bit overflow cases

// function tables
enum arch_t {
    NO_SIMD=0,
    USE_MMX,
    USE_SSE2,
    USE_SSE41,
    USE_SSE42,
    USE_AVX,
    USE_AVX2,
    USE_NEON // aarch64; the x86 values above are ordered by ISA level, this one is never reached from x86
};

typedef uint8_t BYTE;
/*\\\ INCLUDE FILES \\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\*/

typedef unsigned int (SADFunction)(const uint8_t *pSrc, int nSrcPitch,
  const uint8_t *pRef, int nRefPitch);

#endif	// types_HEADER_INCLUDED


/*\\\ EOF \\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\*/
