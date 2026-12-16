// MDegrain1-6, MDegrainN: SIMD kernels for 32 bit float and 16 bit float (half) sources, 32 bit float output
// (half: the float work frame / block buffer, FLOAT16_PLAN.md), and the overlap accumulation of float and half
// sources into a float buffer (MDegrain, MCompensate).
// The same results as the C kernels (Degrain1to6_float_C, DegrainN_C<float>, Degrain1to6_half_C, DegrainN_half_C,
// Overlaps_float_C): x86 without fused multiply-add (the C is not contracted there), AArch64 fused as GCC
// contracts the C (a*b + c*d -> fma(a, b, c*d), see MDegrainN_neon.cpp).

// This program is free software; you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation; either version 2 of the License, or
// (at your option) any later version.

#ifndef __MDEGRAIN_FLOAT_H__
#define __MDEGRAIN_FLOAT_H__

#include "MVDegrain3.h" // Denoise1to6Function, MAX_DEGRAIN
#include "overlap.h"    // OverlapsFunction
#include "types.h"

// the signature of MDegrainN::DenoiseNFunction
typedef void (DegrainNFloatFunction)(BYTE *pDst, int nDstPitch, const BYTE *pSrc, int nSrcPitch,
  const BYTE *pRef[], int Pitch[], int Wall[], int trad);

// nullptr: no SIMD version for the CPU flags (the C kernel stays)
Denoise1to6Function* get_degrain1to6_float_simd(int level, bool half, int cpuFlags);
DegrainNFloatFunction* get_degrainN_float_simd(int blockWidth, int blockHeight, bool half, int cpuFlags);
OverlapsFunction* get_overlaps_float_simd(int blockWidth, int blockHeight, int cpuFlags); // float source
// half source, float accumulator (MCompensate): as Overlaps_half_C
OverlapsFunction* get_overlaps_half_simd(int blockWidth, int blockHeight, int cpuFlags);
// the limit (MDegrain limit < 255) of the float result against the float or half source: as LimitChanges_float_c,
// LimitChanges_srchalf_targetfloat_c
LimitFunction_t* get_limit_float_simd(bool half, int cpuFlags);

#ifdef INTEL_INTRINSICS
// MDegrain_float_avx2.cpp; half needs F16C too
Denoise1to6Function* get_degrain1to6_float_avx2(int level, bool half);
DegrainNFloatFunction* get_degrainN_float_avx2(int blockWidth, int blockHeight, bool half);
OverlapsFunction* get_overlaps_float_avx2(int blockWidth, int blockHeight);
OverlapsFunction* get_overlaps_half_avx2(int blockWidth, int blockHeight);
LimitFunction_t* get_limit_float_avx2(bool half);
#endif
#ifdef NEON_INTRINSICS
// MDegrain_float_neon.cpp (float overlaps: Overlaps_float_neon, already in the table)
Denoise1to6Function* get_degrain1to6_float_neon(int level, bool half);
DegrainNFloatFunction* get_degrainN_half_neon(int blockWidth, int blockHeight);
OverlapsFunction* get_overlaps_half_neon(int blockWidth, int blockHeight);
LimitFunction_t* get_limit_float_neon(bool half);
#endif

#endif
