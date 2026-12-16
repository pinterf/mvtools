// MDegrain float / half SIMD kernels: the dispatcher (MDegrain_float.h)

// This program is free software; you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation; either version 2 of the License, or
// (at your option) any later version.

#include "MDegrain_float.h"
#include "avisynth.h"

Denoise1to6Function* get_degrain1to6_float_simd(int level, bool half, int cpuFlags)
{
#ifdef INTEL_INTRINSICS
  if ((cpuFlags & CPUF_AVX2) && (!half || (cpuFlags & CPUF_F16C)))
    return get_degrain1to6_float_avx2(level, half);
#endif
#ifdef NEON_INTRINSICS
  if (cpuFlags & CPUF_ARM_NEON)
    return get_degrain1to6_float_neon(level, half);
#endif
  (void)level; (void)half; (void)cpuFlags;
  return nullptr;
}

DegrainNFloatFunction* get_degrainN_float_simd(int blockWidth, int blockHeight, bool half, int cpuFlags)
{
#ifdef INTEL_INTRINSICS
  if ((cpuFlags & CPUF_AVX2) && (!half || (cpuFlags & CPUF_F16C)))
    return get_degrainN_float_avx2(blockWidth, blockHeight, half);
#endif
#ifdef NEON_INTRINSICS
  if (half && (cpuFlags & CPUF_ARM_NEON)) // float: DegrainN_float_neon in the MDegrainN table
    return get_degrainN_half_neon(blockWidth, blockHeight);
#endif
  (void)blockWidth; (void)blockHeight; (void)half; (void)cpuFlags;
  return nullptr;
}

OverlapsFunction* get_overlaps_float_simd(int blockWidth, int blockHeight, int cpuFlags)
{
#ifdef INTEL_INTRINSICS
  if (cpuFlags & CPUF_AVX2)
    return get_overlaps_float_avx2(blockWidth, blockHeight);
#endif
  (void)blockWidth; (void)blockHeight; (void)cpuFlags;
  return nullptr; // NEON: Overlaps_float_neon is in the get_overlaps_function table
}

OverlapsFunction* get_overlaps_half_simd(int blockWidth, int blockHeight, int cpuFlags)
{
#ifdef INTEL_INTRINSICS
  if ((cpuFlags & CPUF_AVX2) && (cpuFlags & CPUF_F16C))
    return get_overlaps_half_avx2(blockWidth, blockHeight);
#endif
#ifdef NEON_INTRINSICS
  if (cpuFlags & CPUF_ARM_NEON)
    return get_overlaps_half_neon(blockWidth, blockHeight);
#endif
  (void)blockWidth; (void)blockHeight; (void)cpuFlags;
  return nullptr;
}

LimitFunction_t* get_limit_float_simd(bool half, int cpuFlags)
{
#ifdef INTEL_INTRINSICS
  if ((cpuFlags & CPUF_AVX2) && (!half || (cpuFlags & CPUF_F16C)))
    return get_limit_float_avx2(half);
#endif
#ifdef NEON_INTRINSICS
  if (cpuFlags & CPUF_ARM_NEON)
    return get_limit_float_neon(half);
#endif
  (void)half; (void)cpuFlags;
  return nullptr;
}
