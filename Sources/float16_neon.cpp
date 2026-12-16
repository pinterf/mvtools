// 16 bit float (half) <-> 32 bit float planes with AArch64 NEON fcvtl / fcvtn (base ARMv8-A, no FP16 arithmetic
// extension), as Avisynth+ convert_float16_neon.cpp. fcvtn rounds by FPCR.RMode: round to nearest even is the
// default (Linux, Windows, macOS); with the default FPCR (DN = 0, AHP = 0) the same bits as float16.h.
// 8 samples per step, the rest of the row by the scalar functions.

// This program is free software; you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation; either version 2 of the License, or
// (at your option) any later version.

#include "float16.h"
#include <arm_neon.h>

void half_to_float_plane_neon(uint8_t *dstp, int dstpitch, const uint8_t *srcp, int srcpitch, int width, int height)
{
  for (int y = 0; y < height; y++) {
    const uint16_t *s = reinterpret_cast<const uint16_t *>(srcp + (size_t)y * srcpitch);
    float *d = reinterpret_cast<float *>(dstp + (size_t)y * dstpitch);
    int x = 0;
    for (; x + 8 <= width; x += 8) {
      const float16x8_t h = vreinterpretq_f16_u16(vld1q_u16(s + x));
      vst1q_f32(d + x, vcvt_f32_f16(vget_low_f16(h)));
      vst1q_f32(d + x + 4, vcvt_high_f32_f16(h));
    }
    for (; x < width; x++)
      d[x] = half_to_float(s[x]);
  }
}

void float_to_half_plane_neon(uint8_t *dstp, int dstpitch, const uint8_t *srcp, int srcpitch, int width, int height)
{
  for (int y = 0; y < height; y++) {
    const float *s = reinterpret_cast<const float *>(srcp + (size_t)y * srcpitch);
    uint16_t *d = reinterpret_cast<uint16_t *>(dstp + (size_t)y * dstpitch);
    int x = 0;
    for (; x + 8 <= width; x += 8) {
      const float16x4_t lo = vcvt_f16_f32(vld1q_f32(s + x));
      const float16x8_t h = vcvt_high_f16_f32(lo, vld1q_f32(s + x + 4));
      vst1q_u16(d + x, vreinterpretq_u16_f16(h));
    }
    for (; x < width; x++)
      d[x] = float_to_half(s[x]);
  }
}
