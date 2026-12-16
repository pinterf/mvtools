// 16 bit float (half) <-> 32 bit float planes: C and the dispatcher (float16.h)

// This program is free software; you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation; either version 2 of the License, or
// (at your option) any later version.

#include "float16.h"
#include "avisynth.h" // CPUF_* flags

void half_to_float_plane_c(uint8_t *dstp, int dstpitch, const uint8_t *srcp, int srcpitch, int width, int height)
{
  for (int y = 0; y < height; y++) {
    const uint16_t *s = reinterpret_cast<const uint16_t *>(srcp + (size_t)y * srcpitch);
    float *d = reinterpret_cast<float *>(dstp + (size_t)y * dstpitch);
    for (int x = 0; x < width; x++)
      d[x] = half_to_float(s[x]);
  }
}

void float_to_half_plane_c(uint8_t *dstp, int dstpitch, const uint8_t *srcp, int srcpitch, int width, int height)
{
  for (int y = 0; y < height; y++) {
    const float *s = reinterpret_cast<const float *>(srcp + (size_t)y * srcpitch);
    uint16_t *d = reinterpret_cast<uint16_t *>(dstp + (size_t)y * dstpitch);
    for (int x = 0; x < width; x++)
      d[x] = float_to_half(s[x]);
  }
}

// F16C came before AVX2 (Ivy Bridge, Piledriver); the code is in the AVX2 file, so both flags are needed.
// AArch64: half <-> float conversion is base ARMv8-A (fcvtl, fcvtn), no FP16 arithmetic extension needed.
HalfFloatPlaneFn get_half_to_float_plane_function(int cpuFlags)
{
#ifdef INTEL_INTRINSICS
  if ((cpuFlags & CPUF_AVX2) && (cpuFlags & CPUF_F16C))
    return half_to_float_plane_avx2;
#endif
#ifdef NEON_INTRINSICS
  if (cpuFlags & CPUF_ARM_NEON)
    return half_to_float_plane_neon;
#endif
  (void)cpuFlags;
  return half_to_float_plane_c;
}

HalfFloatPlaneFn get_float_to_half_plane_function(int cpuFlags)
{
#ifdef INTEL_INTRINSICS
  if ((cpuFlags & CPUF_AVX2) && (cpuFlags & CPUF_F16C))
    return float_to_half_plane_avx2;
#endif
#ifdef NEON_INTRINSICS
  if (cpuFlags & CPUF_ARM_NEON)
    return float_to_half_plane_neon;
#endif
  (void)cpuFlags;
  return float_to_half_plane_c;
}
