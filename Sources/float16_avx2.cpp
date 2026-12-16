// 16 bit float (half) <-> 32 bit float planes with F16C (vcvtph2ps, vcvtps2ph), as Avisynth+
// convert_float16_avx2.cpp. Compiled with the AVX2 flags, dispatched on CPUF_AVX2 && CPUF_F16C.
// F16C is enabled on these functions only, by a function attribute: the GCC/Clang AVX2 flags (-mavx2 -mfma) do
// not include it, MSVC and clang-cl /arch:AVX2 do.
// vcvtps2ph with immediate 0 (_MM_FROUND_TO_NEAREST_INT): round to nearest even, independent of MXCSR.RC, the
// same bits as float_to_half (float16.h). 16 samples per step, the rest of the row by the scalar functions.

// This program is free software; you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation; either version 2 of the License, or
// (at your option) any later version.

#include "float16.h"
#include <immintrin.h>

#if defined(__GNUC__) || defined(__clang__) // also clang-cl
#define MV_TARGET_F16C __attribute__((target("f16c")))
#else
#define MV_TARGET_F16C // MSVC: intrinsics need no target flag
#endif

MV_TARGET_F16C
void half_to_float_plane_avx2(uint8_t *dstp, int dstpitch, const uint8_t *srcp, int srcpitch, int width, int height)
{
  for (int y = 0; y < height; y++) {
    const uint16_t *s = reinterpret_cast<const uint16_t *>(srcp + (size_t)y * srcpitch);
    float *d = reinterpret_cast<float *>(dstp + (size_t)y * dstpitch);
    int x = 0;
    for (; x + 16 <= width; x += 16) {
      const __m256 a = _mm256_cvtph_ps(_mm_loadu_si128(reinterpret_cast<const __m128i *>(s + x)));
      const __m256 b = _mm256_cvtph_ps(_mm_loadu_si128(reinterpret_cast<const __m128i *>(s + x + 8)));
      _mm256_storeu_ps(d + x, a);
      _mm256_storeu_ps(d + x + 8, b);
    }
    for (; x < width; x++)
      d[x] = half_to_float(s[x]);
  }
}

MV_TARGET_F16C
void float_to_half_plane_avx2(uint8_t *dstp, int dstpitch, const uint8_t *srcp, int srcpitch, int width, int height)
{
  for (int y = 0; y < height; y++) {
    const float *s = reinterpret_cast<const float *>(srcp + (size_t)y * srcpitch);
    uint16_t *d = reinterpret_cast<uint16_t *>(dstp + (size_t)y * dstpitch);
    int x = 0;
    for (; x + 16 <= width; x += 16) {
      const __m128i a = _mm256_cvtps_ph(_mm256_loadu_ps(s + x), _MM_FROUND_TO_NEAREST_INT);
      const __m128i b = _mm256_cvtps_ph(_mm256_loadu_ps(s + x + 8), _MM_FROUND_TO_NEAREST_INT);
      _mm_storeu_si128(reinterpret_cast<__m128i *>(d + x), a);
      _mm_storeu_si128(reinterpret_cast<__m128i *>(d + x + 8), b);
    }
    for (; x < width; x++)
      d[x] = float_to_half(s[x]);
  }
}
