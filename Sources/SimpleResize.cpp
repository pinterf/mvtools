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

// History: up to 2.7.49 based on Tom Barry's SimpleResize, fixed by Fizick (2005: scale newsize / oldsize,
// block centre alignment, edges); rewritten in 2.7.50.

// Upsizes the block grid (one value per block: vector components or 8 bit masks) to the frame size, bilinear,
// block centres to block centres, the edges are held. Exact: float positions and weights, one rounding at the end.
//
// Separable, in two passes:
// 1. horizontal: each of the oldheight source rows is resized to newwidth values, kept unrounded in hRows.
//    Only the few grid rows are resized here: the per-column offsets / weights are needed oldheight times,
//    not newheight times.
// 2. vertical: each output row blends two hRows rows with the row's weight, h1 + (h2 - h1) * w, then rounds once.
//    A plain streaming blend: the SIMD part.
// Then the output conversion (OutKind): 8 bit mask, 8 bit mask scaled to 10-16 bits, or a vector component
// limited to the frame.
// Rounding: the masks (>= 0) half up; the vectors (signed) half away from zero, symmetric: a negated vector field
// is upsized to the negated result (as the chroma vectors, mv_to_chroma).
// C, SSE2, AVX2 and NEON give the same results, on x86 and aarch64: the same float operations in the same order,
// no fused multiply-add (this file and SimpleResize_neon.cpp are compiled with -ffp-contract=off, CMake: GCC on
// aarch64, and Clang there with -ffp-contract=fast, would contract a + (b - a) * w; SimpleResize_avx2.cpp: pragma).
//
// Up to 2.7.49 integer, 8 bit weights (w = 0..256), vertical pass first (on the grid width), then horizontal
// per output pixel, each rounded:
//   vertical:   (a * (256 - w) + b * w + 128) >> 8
//   horizontal: (a * w1 + b * w2 + 128) >> 8, w1 + w2 = 256
// (the vectors rounded half up as well, the arithmetic shift: +2.5 -> 3, -2.5 -> -2)
// The double rounding put 12-16 % of the pixels 1 off the exact result even on smooth fields; the 8 bit weights
// quantize the position to 1/256 sample (up to (neighbour difference) / 512 error). An integer version with one
// rounding (scale 65536: (h1 * (256 - w) + h2 * w + 32768) >> 16) was measured in 2.7.50: more exact, but slower
// than float (no 32 bit multiply in SSE2, sign handling for the symmetric rounding).

#include "SimpleResize.h"

#include	"avisynth.h"
#ifdef _WIN32
#include <malloc.h> // _aligned_malloc; elsewhere def.h maps it
#endif
#ifdef INTEL_INTRINSICS
#include <emmintrin.h>
#endif
#include "def.h"
#include <algorithm>
#include <cmath>


SimpleResize::SimpleResize(int _newwidth, int _newheight, int _oldwidth, int _oldheight, long CPUFlags)
{
  oldwidth = _oldwidth;
  oldheight = _oldheight;
  newwidth = _newwidth;
  newheight = _newheight;
  SSE2enabled = (CPUFlags & CPUF_SSE2) != 0;
  AVX2enabled = (CPUFlags & CPUF_AVX2) != 0;
  NEONenabled = (CPUFlags & CPUF_ARM_NEON) != 0;

  hOffset = (int*)_aligned_malloc(sizeof(int) * newwidth, 64);
  hOffset1 = (int*)_aligned_malloc(sizeof(int) * newwidth, 64);
  hWeight = (float*)_aligned_malloc(sizeof(float) * newwidth, 64);
  vOffset = (int*)_aligned_malloc(sizeof(int) * newheight, 64);
  vOffset1 = (int*)_aligned_malloc(sizeof(int) * newheight, 64);
  vWeight = (float*)_aligned_malloc(sizeof(float) * newheight, 64);

  hRowsPitch = (newwidth + 15) & ~15; // 64 byte aligned rows
  hRows = (float*)_aligned_malloc(sizeof(float) * hRowsPitch * oldheight, 64);

  srcRow = (float*)_aligned_malloc(sizeof(float) * (oldwidth + 8), 64); // + 8: the 8 float window load
  hBase = (int*)_aligned_malloc(sizeof(int) * (newwidth / 8 + 1), 64);
  hRel = (int*)_aligned_malloc(sizeof(int) * newwidth, 64);
  hRel1 = (int*)_aligned_malloc(sizeof(int) * newwidth, 64);
#ifdef NEON_INTRINSICS
  hIdx = (uint8_t*)_aligned_malloc(8 * newwidth + 64, 64);
#endif

  InitTables();
}

SimpleResize::~SimpleResize()
{
  _aligned_free(hOffset);
  _aligned_free(hOffset1);
  _aligned_free(hWeight);
  _aligned_free(vOffset);
  _aligned_free(vOffset1);
  _aligned_free(vWeight);
  _aligned_free(hRows);
  _aligned_free(srcRow);
  _aligned_free(hBase);
  _aligned_free(hRel);
  _aligned_free(hRel1);
#ifdef NEON_INTRINSICS
  _aligned_free(hIdx);
#endif
}

// Source position of the output sample i, block centre aligned: (i + 0.5) * oldsize / newsize - 0.5.
// Before the first / after the last source centre the edge sample is held.
// Up to 2.7.49 in 1/256 units: j = i * 256 * oldsize / newsize + (128 * oldsize) / newsize - 128 (two integer
// divisions, up to 2/256 sample off; i * 256 * oldsize could overflow int), offset = j >> 8, weight = j & 255.
static void MakeTable(int newsize, int oldsize, int *offset, int *offset1, float *weight)
{
  for (int i = 0; i < newsize; i++)
  {
    double pos = ((double)i + 0.5) * oldsize / newsize - 0.5;
    if (pos < 0) pos = 0; // left / top of the first centre: the first sample
    int k = (int)pos;
    double w = pos - k; // weight of the next sample
    if (k >= oldsize - 1) { k = oldsize - 1; w = 0; } // right / bottom of the last centre: the last sample
    offset[i] = k;
    offset1[i] = std::min(k + 1, oldsize - 1);
    weight[i] = (float)w;
  }
}

void SimpleResize::InitTables()
{
  MakeTable(newwidth, oldwidth, hOffset, hOffset1, hWeight);
  MakeTable(newheight, oldheight, vOffset, vOffset1, vWeight);

  // AVX2 horizontal pass: each 8 outputs read src[hBase[chunk] + 0..7] (one load and a lane permute);
  // possible when no chunk spans more than 8 source samples (upsizing)
  hWindowOK = true;
  for (int x0 = 0; x0 + 8 <= newwidth; x0 += 8) {
    hBase[x0 / 8] = hOffset[x0];
    for (int x = x0; x < x0 + 8; x++) {
      hRel[x] = hOffset[x] - hOffset[x0];
      hRel1[x] = hOffset1[x] - hOffset[x0];
      if (hRel1[x] > 7) hWindowOK = false;
    }
  }
#ifdef NEON_INTRINSICS
  // NEON: the window is 32 bytes (two q registers), a table lookup picks the 4 bytes of a float:
  // per 4 outputs 16 index bytes for a, then 16 for b
  for (int x0 = 0; x0 + 8 <= newwidth; x0 += 8)
    for (int x = x0; x < x0 + 8; x++) {
      uint8_t *q = hIdx + (x / 4) * 32 + (x % 4) * 4;
      for (int k = 0; k < 4; k++) {
        q[k] = (uint8_t)(std::min(hRel[x], 7) * 4 + k);
        q[16 + k] = (uint8_t)(std::min(hRel1[x], 7) * 4 + k);
      }
    }
#endif
}

// pass 1: the oldheight source rows to newwidth unrounded values: a + (b - a) * w
template<typename src_t>
void SimpleResize::ResizeH(const src_t *srcp, int src_pitch)
{
  for (int y = 0; y < oldheight; y++)
  {
    float *h = hRows + y * hRowsPitch;
    int x = 0;
#ifdef INTEL_INTRINSICS
    if (AVX2enabled && hWindowOK) {
      // the source row as float, then 8 outputs per step: one window load, two lane permutes
      for (int i = 0; i < oldwidth; i++)
        srcRow[i] = (float)srcp[i];
      for (int i = oldwidth; i < oldwidth + 8; i++)
        srcRow[i] = 0; // read by the window load, not selected
      x = SimpleResize_HRow_avx2(h, srcRow, hBase, hRel, hRel1, hWeight, newwidth);
    }
#endif
#ifdef NEON_INTRINSICS
    if (NEONenabled && hWindowOK) {
      for (int i = 0; i < oldwidth; i++)
        srcRow[i] = (float)srcp[i];
      for (int i = oldwidth; i < oldwidth + 8; i++)
        srcRow[i] = 0; // read by the window load, not selected
      x = SimpleResize_HRow_neon(h, srcRow, hBase, hIdx, hWeight, newwidth);
    }
#endif
    for (; x < newwidth; x++) {
      const float a = srcp[hOffset[x]];
      const float b = srcp[hOffset1[x]];
      h[x] = a + (b - a) * hWeight[x];
    }
    srcp += src_pitch;
  }
}

// h1 + (h2 - h1) * w, rounded: half up (masks) or half away from zero (vectors), truncation toward zero after +-0.5
template<bool awayFromZero>
static MV_FORCEINLINE int BlendRound(float h1, float h2, float w)
{
  const float v = h1 + (h2 - h1) * w;
  if constexpr (awayFromZero)
    return (int)(v + std::copysign(0.5f, v)); // +-0.5 with the sign of v (as the SIMD code)
  else
    return (int)(v + 0.5f);
}

template<SimpleResize::OutKind OUTK, typename dst_t>
static MV_FORCEINLINE dst_t ConvertMask(int v, const SimpleResize::OutParams &p)
{
  if constexpr (OUTK == SimpleResize::OUT_U8)
    return (dst_t)v; // 0..255: a convex blend of 8 bit values
  else
    return (dst_t)StretchMask(v, p.mask_mul);
}

#ifdef INTEL_INTRINSICS
// 4 x BlendRound
template<bool awayFromZero>
static MV_FORCEINLINE __m128i BlendRound_sse2(const float *r1, const float *r2, __m128 w)
{
  __m128 h1 = _mm_load_ps(r1);
  __m128 h2 = _mm_load_ps(r2);
  __m128 v = _mm_add_ps(h1, _mm_mul_ps(_mm_sub_ps(h2, h1), w));
  __m128 half = _mm_set1_ps(0.5f);
  if constexpr (awayFromZero)
    half = _mm_or_ps(half, _mm_and_ps(v, _mm_set1_ps(-0.0f))); // +-0.5 with the sign of v
  return _mm_cvttps_epi32(_mm_add_ps(v, half));
}
#endif

// pass 2: two hRows rows per output row, then the output conversion
template<SimpleResize::OutKind OUTK, typename dst_t>
void SimpleResize::ResizeV(dst_t *dstp, int dst_pitch, int row_size, int height, const OutParams &p)
{
  constexpr bool awayFromZero = OUTK == OUT_VECTOR;
  for (int y = 0; y < height; y++)
  {
    const float *r1 = hRows + vOffset[y] * hRowsPitch;
    const float *r2 = hRows + vOffset1[y] * hRowsPitch;
    const float w = vWeight[y];
    // OUT_VECTOR limits, [-pos, real_size - 1 - pos] in pel units: x component per pixel, y component per row
    const int realX = (p.real_width << p.nPelLog2) - 1;
    const int minY = -(y << p.nPelLog2);
    const int maxY = ((p.real_height - y) << p.nPelLog2) - 1;
    int x = 0;
#ifdef NEON_INTRINSICS
    if (NEONenabled)
      x = SimpleResize_VRow_neon<OUTK, dst_t>(dstp, r1, r2, w, row_size, y, p);
#endif
#ifdef INTEL_INTRINSICS
    if (AVX2enabled)
      x = SimpleResize_VRow_avx2<OUTK, dst_t>(dstp, r1, r2, w, row_size, y, p);
    else if (SSE2enabled) {
      const __m128 wv = _mm_set1_ps(w);
      __m128i posX = _mm_slli_epi16(_mm_set_epi16(7, 6, 5, 4, 3, 2, 1, 0), p.nPelLog2); // x << nPelLog2 per lane
      const __m128i posStep = _mm_set1_epi16((short)(8 << p.nPelLog2));
      const __m128i realXv = _mm_set1_epi16((short)realX);
      const __m128i minYv = _mm_set1_epi16((short)minY);
      const __m128i maxYv = _mm_set1_epi16((short)maxY);
      // OUT_U16_MASK
      const __m128 mul = _mm_set1_ps(p.mask_mul);
      const __m128 half = _mm_set1_ps(0.5f);
      const __m128i bias = _mm_set1_epi16(-32768);

      for (; x + 8 <= row_size; x += 8) {
        // 8 results as int16: masks 0..255, vectors in the short range
        __m128i v = _mm_packs_epi32(BlendRound_sse2<awayFromZero>(r1 + x, r2 + x, wv), BlendRound_sse2<awayFromZero>(r1 + x + 4, r2 + x + 4, wv));
        if constexpr (OUTK == OUT_U8) {
          _mm_storel_epi64(reinterpret_cast<__m128i *>(dstp + x), _mm_packus_epi16(v, v));
        }
        else if constexpr (OUTK == OUT_U16_MASK) {
          // StretchMask: (int)(v * mask_mul + 0.5f) in float; 0..65535 packed as unsigned with SSE2 only:
          // packs_epi32 of the values biased by -32768, then the bias back
          const __m128i zero = _mm_setzero_si128();
          __m128i lo = _mm_cvttps_epi32(_mm_add_ps(_mm_mul_ps(_mm_cvtepi32_ps(_mm_unpacklo_epi16(v, zero)), mul), half));
          __m128i hi = _mm_cvttps_epi32(_mm_add_ps(_mm_mul_ps(_mm_cvtepi32_ps(_mm_unpackhi_epi16(v, zero)), mul), half));
          const __m128i bias32 = _mm_set1_epi32(32768);
          v = _mm_add_epi16(_mm_packs_epi32(_mm_sub_epi32(lo, bias32), _mm_sub_epi32(hi, bias32)), bias);
          _mm_storeu_si128(reinterpret_cast<__m128i *>(dstp + x), v);
        }
        else {
          if (p.isXpart) {
            v = _mm_max_epi16(_mm_min_epi16(v, _mm_sub_epi16(realXv, posX)), _mm_sub_epi16(_mm_setzero_si128(), posX));
            posX = _mm_add_epi16(posX, posStep);
          }
          else
            v = _mm_max_epi16(_mm_min_epi16(v, maxYv), minYv);
          _mm_storeu_si128(reinterpret_cast<__m128i *>(dstp + x), v);
        }
      }
    }
#endif
    // C (and the SIMD tail). The vector limits: separate x / y loops with plain min / max, so that the compilers
    // can vectorize it (C only builds, e.g. ARM64)
    if constexpr (OUTK == OUT_VECTOR) {
      if (p.isXpart) {
        for (; x < row_size; x++) {
          const int pos = x << p.nPelLog2;
          dstp[x] = (dst_t)std::max(std::min(BlendRound<true>(r1[x], r2[x], w), realX - pos), -pos);
        }
      }
      else {
        for (; x < row_size; x++)
          dstp[x] = (dst_t)std::max(std::min(BlendRound<true>(r1[x], r2[x], w), maxY), minY);
      }
    }
    else {
      for (; x < row_size; x++)
        dstp[x] = ConvertMask<OUTK, dst_t>(BlendRound<false>(r1[x], r2[x], w), p);
    }
    dstp += dst_pitch;
  }
}

void SimpleResize::SimpleResizeDo_uint8_to_uint16(uint8_t *dstp, int row_size, int height, int dst_pitch,
  const uint8_t* srcp, int /*src_row_size*/, int src_pitch, int bits_per_pixel)
{
  OutParams p = { 0, true, 0, 0, StretchMaskMul(bits_per_pixel) };
  ResizeH(srcp, src_pitch);
  ResizeV<OUT_U16_MASK>(reinterpret_cast<uint16_t *>(dstp), dst_pitch / (int)sizeof(uint16_t), row_size, height, p);
}

void SimpleResize::SimpleResizeDo_uint8(uint8_t *dstp, int row_size, int height, int dst_pitch,
  const uint8_t* srcp, int /*src_row_size*/, int src_pitch)
{
  OutParams p = { 0, true, 0, 0, 1.0f };
  ResizeH(srcp, src_pitch);
  ResizeV<OUT_U8>(dstp, dst_pitch, row_size, height, p);
}

// Vector components (x or y, pel units). The upsized field may point out of the frame (the grid can be larger
// than the frame, the bilinear blend of the edge blocks), such vectors would address the reference frame out of
// its buffer in MFlow / MFlowInter / MFlowFps / MFlowBlur: they are limited to the real_width x real_height frame,
// in pel units ((size << nPelLog2) - 1 at most).
void SimpleResize::SimpleResizeDo_int16(short *dstp, int row_size, int height, int dst_pitch,
  const short* srcp, int /*src_row_size*/, int src_pitch, int nPel, bool isXpart, int real_width, int real_height)
{
  const int nPelLog2 = nPel == 4 ? 2 : nPel == 2 ? 1 : 0;
  OutParams p = { nPelLog2, isXpart, real_width, real_height, 1.0f };
  ResizeH(srcp, src_pitch);
  ResizeV<OUT_VECTOR>(dstp, dst_pitch, row_size, height, p);
}
