// 16 bit float (IEEE 754 binary16, "half") <-> 32 bit float, scalar C.
// From Avisynth+ core/float16.h (2026-12-06), the same functions and bits.
// Samples are stored as uint16_t; all calculation is done in float (no half arithmetic).
// float -> half: round to nearest, ties to even, as x86 F16C (_mm_cvtps_ph, immediate 0) and AArch64 fcvtn
// do; overflow gives infinity, half subnormals are kept, NaN stays NaN (quiet, upper payload bits kept).
// half -> float is exact. SIMD paths must give the same bits as these functions.
// Linkage: static inline on purpose (files compiled with different instruction sets include it: no COMDAT
// folding to a copy with AVX2 instructions).

// This program is free software; you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation; either version 2 of the License, or
// (at your option) any later version.

#ifndef __MV_FLOAT16_H__
#define __MV_FLOAT16_H__

#include <cstdint>
#include <cstring>
#include "types.h" // INTEL_INTRINSICS, NEON_INTRINSICS

static inline float half_to_float(uint16_t h)
{
  const uint32_t sign = (uint32_t)(h & 0x8000) << 16;
  const uint32_t exp = (h >> 10) & 0x1F;
  const uint32_t mant = h & 0x3FF;
  uint32_t bits;
  if (exp == 0) {
    // zero or subnormal: the value is mant * 2^-24. mant has at most 10 bits and 2^-24 is a power of two,
    // so the float product is exact: no normalization loop or leading bit search needed.
    const float f = (float)mant * (1.0f / 16777216.0f);
    memcpy(&bits, &f, sizeof(bits));
    bits |= sign;
  }
  else if (exp == 31)
    bits = sign | 0x7F800000 | (mant << 13) | (mant ? 0x400000 : 0); // Inf; NaN made quiet
  else
    bits = sign | ((exp + (127 - 15)) << 23) | (mant << 13);
  float f;
  memcpy(&f, &bits, sizeof(f));
  return f;
}

static inline uint16_t float_to_half(float f)
{
  uint32_t u;
  memcpy(&u, &f, sizeof(u));
  const uint16_t sign = (uint16_t)((u >> 16) & 0x8000);
  uint32_t a = u & 0x7FFFFFFF;
  if (a >= 0x7F800000) // Inf or NaN
    return a > 0x7F800000 ? (uint16_t)(sign | 0x7E00 | ((a >> 13) & 0x3FF)) : (uint16_t)(sign | 0x7C00);
  if (a >= 0x477FF000) // 65520.0 and above: rounds to infinity (largest half is 65504)
    return (uint16_t)(sign | 0x7C00);
  // Round to nearest even without comparisons: add (halfway - 1) + (lowest kept bit), then shift.
  // remainder > halfway: carries; == halfway: carries only when the kept lowest bit is 1 (odd -> even);
  // < halfway: never carries (at most 2 * halfway - 1). A carry into the exponent field is right.
  if (a < 0x38800000) { // below 2^-14: half subnormal or zero
    if (a <= 0x33000000) // up to 2^-25: zero (2^-25 is the tie between 0 and 2^-24, even is 0)
      return sign;
    const uint32_t e = a >> 23;
    const uint32_t m = (a & 0x7FFFFF) | 0x800000;
    const uint32_t shift = 126 - e; // 14..24; result unit is 2^-24
    const uint32_t r = (m + ((1u << (shift - 1)) - 1) + ((m >> shift) & 1)) >> shift;
    return (uint16_t)(sign | r); // r == 0x400 is the smallest normal, encoded right
  }
  a -= (uint32_t)(127 - 15) << 23; // rebias the exponent
  const uint32_t r = (a + 0x0FFF + ((a >> 13) & 1)) >> 13;
  return (uint16_t)(sign | r);
}


// Whole plane conversions: half -> float and float -> half, width in samples, exactly width samples per row
// (callers convert parts of rows and mvtools' own buffers too). Pointers and pitches in bytes.
// float16.cpp (C), float16_avx2.cpp (F16C), float16_neon.cpp (fcvtl / fcvtn): the same bits as the scalar
// functions above.
typedef void (*HalfFloatPlaneFn)(uint8_t *dstp, int dstpitch, const uint8_t *srcp, int srcpitch, int width, int height);
void half_to_float_plane_c(uint8_t *dstp, int dstpitch, const uint8_t *srcp, int srcpitch, int width, int height);
void float_to_half_plane_c(uint8_t *dstp, int dstpitch, const uint8_t *srcp, int srcpitch, int width, int height);
#ifdef INTEL_INTRINSICS
void half_to_float_plane_avx2(uint8_t *dstp, int dstpitch, const uint8_t *srcp, int srcpitch, int width, int height);
void float_to_half_plane_avx2(uint8_t *dstp, int dstpitch, const uint8_t *srcp, int srcpitch, int width, int height);
#endif
#ifdef NEON_INTRINSICS
void half_to_float_plane_neon(uint8_t *dstp, int dstpitch, const uint8_t *srcp, int srcpitch, int width, int height);
void float_to_half_plane_neon(uint8_t *dstp, int dstpitch, const uint8_t *srcp, int srcpitch, int width, int height);
#endif
// the fastest version for the CPU flags (0: C)
HalfFloatPlaneFn get_half_to_float_plane_function(int cpuFlags);
HalfFloatPlaneFn get_float_to_half_plane_function(int cpuFlags);

#endif // __MV_FLOAT16_H__
