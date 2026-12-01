// AVX2 horizontal and vertical passes of SimpleResize (see SimpleResize.cpp): the same results as the C and SSE2 code.

// See legal notice in Copying.txt for more information

// This program is free software; you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation; either version 2 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program; if not, write to the Free Software
// Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA, or visit
// http://www.gnu.org/copyleft/gpl.html .

#include "SimpleResize.h"
#include "avisynth.h"
#include "def.h"

#ifdef INTEL_INTRINSICS
#include <immintrin.h>

// The float blend must be h1 + (h2 - h1) * w with a separate multiply and add, as in the C code: the file is
// compiled with FMA allowed, GCC (and Clang with -ffp-contract=fast) may fuse the intrinsics otherwise.
#if defined(__clang__)
#pragma clang fp contract(off)
#elif defined(__GNUC__)
#pragma GCC optimize("fp-contract=off")
#endif

// 8 x BlendRound (SimpleResize.cpp): masks half up, vectors half away from zero, truncation after +-0.5
template<bool awayFromZero>
static MV_FORCEINLINE __m256i BlendRound_avx2(const float *r1, const float *r2, __m256 w)
{
  __m256 h1 = _mm256_load_ps(r1);
  __m256 h2 = _mm256_load_ps(r2);
  __m256 v = _mm256_add_ps(h1, _mm256_mul_ps(_mm256_sub_ps(h2, h1), w));
  __m256 half = _mm256_set1_ps(0.5f);
  if constexpr (awayFromZero)
    half = _mm256_or_ps(half, _mm256_and_ps(v, _mm256_set1_ps(-0.0f))); // +-0.5 with the sign of v
  return _mm256_cvttps_epi32(_mm256_add_ps(v, half));
}

// one output row; ISX: OUT_VECTOR x component (the limits depend on x, the lane positions step by 16 per loop)
template<SimpleResize::OutKind OUTK, typename dst_t, bool ISX>
static int VRow_avx2(dst_t *dstp, const float *r1, const float *r2, float w, int row_size, int y, const SimpleResize::OutParams &p)
{
  constexpr bool awayFromZero = OUTK == SimpleResize::OUT_VECTOR;
  const __m256 wv = _mm256_set1_ps(w);
  // OUT_VECTOR limits (int16), [-pos, real_size - 1 - pos] in pel units:
  // x component: pos per lane (x << nPelLog2), y component: one pos for the row
  __m256i pos = _mm256_slli_epi16(_mm256_setr_epi16(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15), p.nPelLog2);
  const __m256i posStep = _mm256_set1_epi16((short)(16 << p.nPelLog2));
  const __m256i realX = _mm256_set1_epi16((short)((p.real_width << p.nPelLog2) - 1));
  const __m256i minY = _mm256_set1_epi16((short)-(y << p.nPelLog2));
  const __m256i maxY = _mm256_set1_epi16((short)(((p.real_height - y) << p.nPelLog2) - 1));
  // OUT_U16_MASK
  const __m256 mul = _mm256_set1_ps(p.mask_mul);
  const __m256 half = _mm256_set1_ps(0.5f);

  int x = 0;
  for (; x + 16 <= row_size; x += 16) {
    // 16 results as int16: masks 0..255, vectors in the short range. packs works per 128 bit lane
    // (a0-3 b0-3 | a4-7 b4-7): the 64 bit quarters are put back in order
    __m256i v = _mm256_packs_epi32(BlendRound_avx2<awayFromZero>(r1 + x, r2 + x, wv), BlendRound_avx2<awayFromZero>(r1 + x + 8, r2 + x + 8, wv));
    v = _mm256_permute4x64_epi64(v, _MM_SHUFFLE(3, 1, 2, 0));
    if constexpr (OUTK == SimpleResize::OUT_U8) {
      __m128i b = _mm_packus_epi16(_mm256_castsi256_si128(v), _mm256_extracti128_si256(v, 1));
      _mm_storeu_si128(reinterpret_cast<__m128i *>(dstp + x), b);
    }
    else if constexpr (OUTK == SimpleResize::OUT_U16_MASK) {
      // StretchMask: (int)(v * mask_mul + 0.5f) in float (exact also if fused, see StretchMask)
      __m256i lo = _mm256_cvttps_epi32(_mm256_add_ps(_mm256_mul_ps(_mm256_cvtepi32_ps(_mm256_cvtepu16_epi32(_mm256_castsi256_si128(v))), mul), half));
      __m256i hi = _mm256_cvttps_epi32(_mm256_add_ps(_mm256_mul_ps(_mm256_cvtepi32_ps(_mm256_cvtepu16_epi32(_mm256_extracti128_si256(v, 1))), mul), half));
      // packus works per 128 bit lane (lo0-3 hi0-3 | lo4-7 hi4-7): the 64 bit quarters are put back in order
      v = _mm256_permute4x64_epi64(_mm256_packus_epi32(lo, hi), _MM_SHUFFLE(3, 1, 2, 0));
      _mm256_storeu_si256(reinterpret_cast<__m256i *>(dstp + x), v);
    }
    else {
      if constexpr (ISX) {
        v = _mm256_max_epi16(_mm256_min_epi16(v, _mm256_sub_epi16(realX, pos)), _mm256_sub_epi16(_mm256_setzero_si256(), pos));
        pos = _mm256_add_epi16(pos, posStep);
      }
      else
        v = _mm256_max_epi16(_mm256_min_epi16(v, maxY), minY);
      _mm256_storeu_si256(reinterpret_cast<__m256i *>(dstp + x), v);
    }
  }
  return x;
}

template<SimpleResize::OutKind OUTK, typename dst_t>
int SimpleResize_VRow_avx2(dst_t *dstp, const float *r1, const float *r2, float w, int row_size, int y, const SimpleResize::OutParams &p)
{
  if constexpr (OUTK == SimpleResize::OUT_VECTOR) {
    if (p.isXpart)
      return VRow_avx2<OUTK, dst_t, true>(dstp, r1, r2, w, row_size, y, p);
  }
  return VRow_avx2<OUTK, dst_t, false>(dstp, r1, r2, w, row_size, y, p);
}

template int SimpleResize_VRow_avx2<SimpleResize::OUT_U8, uint8_t>(uint8_t *, const float *, const float *, float, int, int, const SimpleResize::OutParams &);
template int SimpleResize_VRow_avx2<SimpleResize::OUT_U16_MASK, uint16_t>(uint16_t *, const float *, const float *, float, int, int, const SimpleResize::OutParams &);
template int SimpleResize_VRow_avx2<SimpleResize::OUT_VECTOR, short>(short *, const float *, const float *, float, int, int, const SimpleResize::OutParams &);

int SimpleResize_HRow_avx2(float *h, const float *src, const int *base, const int *rel, const int *rel1, const float *weight, int width)
{
  int x = 0;
  for (; x + 8 <= width; x += 8) {
    // the 8 outputs read within src[base .. base + 7]: one load, the lanes picked with a permute
    __m256 window = _mm256_loadu_ps(src + base[x / 8]);
    __m256 a = _mm256_permutevar8x32_ps(window, _mm256_load_si256(reinterpret_cast<const __m256i *>(rel + x)));
    __m256 b = _mm256_permutevar8x32_ps(window, _mm256_load_si256(reinterpret_cast<const __m256i *>(rel1 + x)));
    __m256 w = _mm256_load_ps(weight + x);
    _mm256_store_ps(h + x, _mm256_add_ps(a, _mm256_mul_ps(_mm256_sub_ps(b, a), w)));
  }
  return x;
}

#endif // INTEL_INTRINSICS
