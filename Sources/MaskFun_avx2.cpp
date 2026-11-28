// AVX2 flow interpolation kernels (FlowInter, FlowInterExtra, FlowInterSimple; see MaskFun.hpp for the C)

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

// 8 and 16 bit pixels, 8 pixels per step in 32 bit lanes; the same results as the C kernels:
// - the vector scaling (v * t) >> 8, the addresses vy * pitch + vx + (x << pel) as in C;
// - the fetch: where the 8 addresses are consecutive (in the pel step; a block area with one vector) one load,
//   else a gather (32 bit, masked; reads up to 3 bytes past the pixel: the reference planes are Avisynth frames
//   (super / finest clip) with padding);
// - the blend in float, the operations of the C in the same order (see MaskFun.hpp), rounded half up.
// The row tail (width % 8) is done by the C kernel on the remaining columns.

// The float operations must be the same as in the C (separate multiply and add). The file is
// built with FMA allowed: no contraction, also for the C kernels included below (the row tails).
#if defined(__clang__)
#pragma clang fp contract(off)
#elif defined(__GNUC__)
#pragma GCC optimize("fp-contract=off")
#endif

#include "MaskFun.h" // includes MaskFun.hpp (the C kernels, used for the row tails)
#include "def.h"
#include <immintrin.h>

// 8 pixels at the addresses adr (pixel units). Consecutive in the pel step (adr[i] == adr[0] + (i << NPELL2)):
// one load (pel 2 and 4: the 32 bit lane holds the wanted pixel in its low part, the rest is masked off),
// else a gather. (A gather-free 16 pixel window with vpermd was measured in 2.7.50: no gain on this path.)
template<typename pixel_t, int NPELL2>
static MV_FORCEINLINE __m256i Fetch(const pixel_t *p, __m256i adr, __m256i laneStep)
{
  const int a0 = _mm256_cvtsi256_si32(adr);
  const __m256i expect = _mm256_add_epi32(_mm256_set1_epi32(a0), laneStep);
  const bool consecutive = _mm256_movemask_epi8(_mm256_cmpeq_epi32(adr, expect)) == -1;
  if constexpr (sizeof(pixel_t) == 1) {
    if (consecutive) {
      if constexpr (NPELL2 == 0)
        return _mm256_cvtepu8_epi32(_mm_loadl_epi64(reinterpret_cast<const __m128i *>(p + a0)));
      else if constexpr (NPELL2 == 1) // bytes 0, 2, .., 14: as 16 bit words, the low byte
        return _mm256_and_si256(_mm256_cvtepu16_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i *>(p + a0))), _mm256_set1_epi32(0xFF));
      else // bytes 0, 4, .., 28: the low byte of each 32 bit lane
        return _mm256_and_si256(_mm256_loadu_si256(reinterpret_cast<const __m256i *>(p + a0)), _mm256_set1_epi32(0xFF));
    }
    return _mm256_and_si256(_mm256_i32gather_epi32(reinterpret_cast<const int *>(p), adr, 1), _mm256_set1_epi32(0xFF));
  }
  else {
    if (consecutive) {
      if constexpr (NPELL2 == 0)
        return _mm256_cvtepu16_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i *>(p + a0)));
      else if constexpr (NPELL2 == 1) // words 0, 2, .., 14: the low word of each 32 bit lane
        return _mm256_and_si256(_mm256_loadu_si256(reinterpret_cast<const __m256i *>(p + a0)), _mm256_set1_epi32(0xFFFF));
    }
    return _mm256_and_si256(_mm256_i32gather_epi32(reinterpret_cast<const int *>(p), adr, 2), _mm256_set1_epi32(0xFFFF));
  }
}

// 8 results (0..65535 in 32 bit lanes) to pixels
template<typename pixel_t>
static MV_FORCEINLINE void Store8(pixel_t *dst, __m256i q)
{
  __m256i p = _mm256_packus_epi32(q, q);                  // per 128 bit lane: q0-3 q0-3 | q4-7 q4-7
  p = _mm256_permute4x64_epi64(p, _MM_SHUFFLE(3, 1, 2, 0)); // q0-3 q4-7 ...
  const __m128i w = _mm256_castsi256_si128(p);
  if constexpr (sizeof(pixel_t) == 1)
    _mm_storel_epi64(reinterpret_cast<__m128i *>(dst), _mm_packus_epi16(w, w));
  else
    _mm_storeu_si128(reinterpret_cast<__m128i *>(dst), w);
}

// the mask 0..255 as m / 255; the result rounded half up
static MV_FORCEINLINE __m256 MaskF32(__m256i m) { return _mm256_mul_ps(_mm256_cvtepi32_ps(m), _mm256_set1_ps(1.0f / 255.0f)); }
static MV_FORCEINLINE __m256i RoundHalfUp(__m256 v) { return _mm256_cvttps_epi32(_mm256_add_ps(v, _mm256_set1_ps(0.5f))); }

// the vector component scaled to the intermediate time: (v * t) >> 8 (arithmetic shift, as the C)
static MV_FORCEINLINE __m256i ScaleVec(const short *v, __m256i t)
{
  return _mm256_srai_epi32(_mm256_mullo_epi32(_mm256_cvtepi16_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i *>(v))), t), 8);
}
static MV_FORCEINLINE __m256i LoadMask(const uint8_t *m)
{
  return _mm256_cvtepu8_epi32(_mm_loadl_epi64(reinterpret_cast<const __m128i *>(m)));
}

// the common setup of a kernel: pixel pitches, the lane positions (x << pel)
#define FLOW_AVX2_SETUP \
  const int dpitch = dst_pitch / (int)sizeof(pixel_t); \
  const int rpitch = ref_pitch / (int)sizeof(pixel_t); \
  pixel_t *pdst = reinterpret_cast<pixel_t *>(pdst8); \
  const pixel_t *prefB = reinterpret_cast<const pixel_t *>(prefB8); \
  const pixel_t *prefF = reinterpret_cast<const pixel_t *>(prefF8); \
  const __m256i laneStep = _mm256_slli_epi32(_mm256_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7), NPELL2); \
  const __m256i pitchv = _mm256_set1_epi32(rpitch); \
  const __m256i tF = _mm256_set1_epi32(time256); \
  const __m256i tB = _mm256_set1_epi32(256 - time256); \
\
  const float time256_f = time256 / 256.0f; /* as the C */ \
  const __m256 tf = _mm256_set1_ps(time256_f); \
  const __m256 itf = _mm256_set1_ps(1.0f - time256_f); \
  const int width8 = width & ~7;

// the C kernel on the columns width8.. (the pointers moved to that column)
#define FLOW_AVX2_TAIL(cfunc, ...) \
  if (width8 < width) \
    cfunc<pixel_t, NPELL2>(pdst8 + width8 * sizeof(pixel_t), dst_pitch, \
      prefB8 + (width8 << NPELL2) * sizeof(pixel_t), prefF8 + (width8 << NPELL2) * sizeof(pixel_t), ref_pitch, \
      VXFullB + width8, VXFullF + width8, VYFullB + width8, VYFullF + width8, MaskB + width8, MaskF + width8, \
      VPitch, width - width8, height, time256 __VA_ARGS__);

template<typename pixel_t, int NPELL2>
void FlowInterSimple_avx2(
  uint8_t *pdst8, int dst_pitch, const uint8_t *prefB8, const uint8_t *prefF8, int ref_pitch,
  short *VXFullB, short *VXFullF, short *VYFullB, short *VYFullF, uint8_t *MaskB, uint8_t *MaskF,
  int VPitch, int width, int height, int time256)
{
  FLOW_AVX2_SETUP
  const uint8_t *mB = MaskB, *mFp = MaskF;
  const short *vxB = VXFullB, *vyB = VYFullB, *vxF = VXFullF, *vyF = VYFullF;
  for (int h = 0; h < height; h++)
  {
    for (int w = 0; w < width8; w += 8) {
      const __m256i pos = _mm256_add_epi32(_mm256_set1_epi32(w << NPELL2), laneStep);
      const __m256i adrF = _mm256_add_epi32(_mm256_add_epi32(_mm256_mullo_epi32(ScaleVec(vyF + w, tF), pitchv), ScaleVec(vxF + w, tF)), pos);
      const __m256i adrB = _mm256_add_epi32(_mm256_add_epi32(_mm256_mullo_epi32(ScaleVec(vyB + w, tB), pitchv), ScaleVec(vxB + w, tB)), pos);
      const __m256i F = Fetch<pixel_t, NPELL2>(prefF, adrF, laneStep);
      const __m256i B = Fetch<pixel_t, NPELL2>(prefB, adrB, laneStep);
      const __m256i mF = LoadMask(mFp + w);
      const __m256i mBv = LoadMask(mB + w);
      __m256i q;
      const __m256 fF = _mm256_cvtepi32_ps(F), fB = _mm256_cvtepi32_ps(B);
      const __m256 mFf = MaskF32(mF), mBf = MaskF32(mBv);
      if (time256 == 128) {
        // ((F + B) + (B - F) * (mF - mB)) * 0.5
        const __m256 v = _mm256_mul_ps(_mm256_add_ps(_mm256_add_ps(fF, fB), _mm256_mul_ps(_mm256_sub_ps(fB, fF), _mm256_sub_ps(mFf, mBf))), _mm256_set1_ps(0.5f));
        q = RoundHalfUp(v);
      }
      else {
        const __m256 one = _mm256_set1_ps(1.0f);
        const __m256 p1 = _mm256_add_ps(_mm256_mul_ps(fF, _mm256_sub_ps(one, mFf)), _mm256_mul_ps(fB, mFf));
        const __m256 p2 = _mm256_add_ps(_mm256_mul_ps(fB, _mm256_sub_ps(one, mBf)), _mm256_mul_ps(fF, mBf));
        q = RoundHalfUp(_mm256_add_ps(_mm256_mul_ps(p1, itf), _mm256_mul_ps(p2, tf)));
      }
      Store8(pdst + w, q);
    }
    pdst += dpitch;
    prefB += rpitch << NPELL2;
    prefF += rpitch << NPELL2;
    vxB += VPitch; vyB += VPitch; vxF += VPitch; vyF += VPitch;
    mB += VPitch; mFp += VPitch;
  }
  FLOW_AVX2_TAIL(FlowInterSimple_NPel, )
}

template<typename pixel_t, int NPELL2>
void FlowInter_avx2(
  uint8_t *pdst8, int dst_pitch, const uint8_t *prefB8, const uint8_t *prefF8, int ref_pitch,
  short *VXFullB, short *VXFullF, short *VYFullB, short *VYFullF, uint8_t *MaskB, uint8_t *MaskF,
  int VPitch, int width, int height, int time256)
{
  FLOW_AVX2_SETUP
  const uint8_t *mB = MaskB, *mFp = MaskF;
  const short *vxB = VXFullB, *vyB = VYFullB, *vxF = VXFullF, *vyF = VYFullF;
  for (int h = 0; h < height; h++)
  {
    for (int w = 0; w < width8; w += 8) {
      const __m256i pos = _mm256_add_epi32(_mm256_set1_epi32(w << NPELL2), laneStep);
      const __m256i adrF = _mm256_add_epi32(_mm256_add_epi32(_mm256_mullo_epi32(ScaleVec(vyF + w, tF), pitchv), ScaleVec(vxF + w, tF)), pos);
      const __m256i adrB = _mm256_add_epi32(_mm256_add_epi32(_mm256_mullo_epi32(ScaleVec(vyB + w, tB), pitchv), ScaleVec(vxB + w, tB)), pos);
      const __m256i F = Fetch<pixel_t, NPELL2>(prefF, adrF, laneStep);
      const __m256i B = Fetch<pixel_t, NPELL2>(prefB, adrB, laneStep);
      const __m256i F0 = Fetch<pixel_t, NPELL2>(prefF, pos, laneStep); // zero vector
      const __m256i B0 = Fetch<pixel_t, NPELL2>(prefB, pos, laneStep);
      const __m256i mF = LoadMask(mFp + w);
      const __m256i mBv = LoadMask(mB + w);
      const __m256 one = _mm256_set1_ps(1.0f);
      const __m256 fF = _mm256_cvtepi32_ps(F), fB = _mm256_cvtepi32_ps(B);
      const __m256 mFf = MaskF32(mF), mBf = MaskF32(mBv);
      const __m256 a = _mm256_sub_ps(one, mFf), c = _mm256_sub_ps(one, mBf);
      const __m256 x1 = _mm256_add_ps(_mm256_mul_ps(fB, c), _mm256_mul_ps(mBf, _mm256_cvtepi32_ps(F0)));
      const __m256 x2 = _mm256_add_ps(_mm256_mul_ps(fF, a), _mm256_mul_ps(mFf, _mm256_cvtepi32_ps(B0)));
      const __m256 sF = _mm256_add_ps(_mm256_mul_ps(fF, a), _mm256_mul_ps(mFf, x1));
      const __m256 sB = _mm256_add_ps(_mm256_mul_ps(fB, c), _mm256_mul_ps(mBf, x2));
      const __m256i q = RoundHalfUp(_mm256_add_ps(_mm256_mul_ps(sF, itf), _mm256_mul_ps(sB, tf)));
      Store8(pdst + w, q);
    }
    pdst += dpitch;
    prefB += rpitch << NPELL2;
    prefF += rpitch << NPELL2;
    vxB += VPitch; vyB += VPitch; vxF += VPitch; vyF += VPitch;
    mB += VPitch; mFp += VPitch;
  }
  FLOW_AVX2_TAIL(FlowInter_NPel, )
}

template<typename pixel_t, int NPELL2>
void FlowInterExtra_avx2(
  uint8_t *pdst8, int dst_pitch, const uint8_t *prefB8, const uint8_t *prefF8, int ref_pitch,
  short *VXFullB, short *VXFullF, short *VYFullB, short *VYFullF, uint8_t *MaskB, uint8_t *MaskF,
  int VPitch, int width, int height, int time256,
  short *VXFullBB, short *VXFullFF, short *VYFullBB, short *VYFullFF)
{
  FLOW_AVX2_SETUP
  const uint8_t *mB = MaskB, *mFp = MaskF;
  const short *vxB = VXFullB, *vyB = VYFullB, *vxF = VXFullF, *vyF = VYFullF;
  const short *vxBB = VXFullBB, *vyBB = VYFullBB, *vxFF = VXFullFF, *vyFF = VYFullFF;
  for (int h = 0; h < height; h++)
  {
    for (int w = 0; w < width8; w += 8) {
      const __m256i pos = _mm256_add_epi32(_mm256_set1_epi32(w << NPELL2), laneStep);
      const __m256i F = Fetch<pixel_t, NPELL2>(prefF, _mm256_add_epi32(_mm256_add_epi32(_mm256_mullo_epi32(ScaleVec(vyF + w, tF), pitchv), ScaleVec(vxF + w, tF)), pos), laneStep);
      const __m256i FF = Fetch<pixel_t, NPELL2>(prefF, _mm256_add_epi32(_mm256_add_epi32(_mm256_mullo_epi32(ScaleVec(vyFF + w, tF), pitchv), ScaleVec(vxFF + w, tF)), pos), laneStep);
      const __m256i B = Fetch<pixel_t, NPELL2>(prefB, _mm256_add_epi32(_mm256_add_epi32(_mm256_mullo_epi32(ScaleVec(vyB + w, tB), pitchv), ScaleVec(vxB + w, tB)), pos), laneStep);
      const __m256i BB = Fetch<pixel_t, NPELL2>(prefB, _mm256_add_epi32(_mm256_add_epi32(_mm256_mullo_epi32(ScaleVec(vyBB + w, tB), pitchv), ScaleVec(vxBB + w, tB)), pos), laneStep);
      const __m256i minfb = _mm256_min_epi32(F, B);
      const __m256i maxfb = _mm256_max_epi32(F, B);
      // Median3r(minfb, x, maxfb) with minfb <= maxfb: x clamped to [minfb, maxfb]
      const __m256i medBB = _mm256_min_epi32(_mm256_max_epi32(BB, minfb), maxfb);
      const __m256i medFF = _mm256_min_epi32(_mm256_max_epi32(FF, minfb), maxfb);
      const __m256i mF = LoadMask(mFp + w);
      const __m256i mBv = LoadMask(mB + w);
      const __m256 one = _mm256_set1_ps(1.0f);
      const __m256 mFf = MaskF32(mF), mBf = MaskF32(mBv);
      const __m256 sF = _mm256_add_ps(_mm256_mul_ps(_mm256_cvtepi32_ps(medBB), mFf), _mm256_mul_ps(_mm256_cvtepi32_ps(F), _mm256_sub_ps(one, mFf)));
      const __m256 sB = _mm256_add_ps(_mm256_mul_ps(_mm256_cvtepi32_ps(medFF), mBf), _mm256_mul_ps(_mm256_cvtepi32_ps(B), _mm256_sub_ps(one, mBf)));
      const __m256i q = RoundHalfUp(_mm256_add_ps(_mm256_mul_ps(sF, itf), _mm256_mul_ps(sB, tf)));
      Store8(pdst + w, q);
    }
    pdst += dpitch;
    prefB += rpitch << NPELL2;
    prefF += rpitch << NPELL2;
    vxB += VPitch; vyB += VPitch; vxF += VPitch; vyF += VPitch;
    vxBB += VPitch; vyBB += VPitch; vxFF += VPitch; vyFF += VPitch;
    mB += VPitch; mFp += VPitch;
  }
  FLOW_AVX2_TAIL(FlowInterExtra_NPel, , VXFullBB + width8, VXFullFF + width8, VYFullBB + width8, VYFullFF + width8)
}

#define FLOW_AVX2_INSTANTIATE(pixel_t, NPELL2) \
template void FlowInterSimple_avx2<pixel_t, NPELL2>(uint8_t *, int, const uint8_t *, const uint8_t *, int, \
  short *, short *, short *, short *, uint8_t *, uint8_t *, int, int, int, int); \
template void FlowInter_avx2<pixel_t, NPELL2>(uint8_t *, int, const uint8_t *, const uint8_t *, int, \
  short *, short *, short *, short *, uint8_t *, uint8_t *, int, int, int, int); \
template void FlowInterExtra_avx2<pixel_t, NPELL2>(uint8_t *, int, const uint8_t *, const uint8_t *, int, \
  short *, short *, short *, short *, uint8_t *, uint8_t *, int, int, int, int, short *, short *, short *, short *);

FLOW_AVX2_INSTANTIATE(uint8_t, 0)
FLOW_AVX2_INSTANTIATE(uint8_t, 1)
FLOW_AVX2_INSTANTIATE(uint8_t, 2)
FLOW_AVX2_INSTANTIATE(uint16_t, 0)
FLOW_AVX2_INSTANTIATE(uint16_t, 1)
FLOW_AVX2_INSTANTIATE(uint16_t, 2)

static MV_FORCEINLINE __m128i LoadV8(const short *v) { return _mm_loadu_si128(reinterpret_cast<const __m128i *>(v)); }

// MFlow fetch mode (see MVFlow::Fetch_NPel): pdst[x] = pref[vy * pitch + vx + (x << pel)],
// vx = (VX * t + 128) >> 8 (arithmetic shift, as the C). The row tail (width % 8) in C.
template<typename pixel_t, int NPELL2>
void FlowFetch_avx2(uint8_t *pdst8, int dst_pitch, const uint8_t *pref8, int ref_pitch,
  const short *VXFull, int VXPitch, const short *VYFull, int VYPitch, int width, int height, int time256)
{
  const int dpitch = dst_pitch / (int)sizeof(pixel_t);
  const int rpitch = ref_pitch / (int)sizeof(pixel_t);
  pixel_t *pdst = reinterpret_cast<pixel_t *>(pdst8);
  const pixel_t *pref = reinterpret_cast<const pixel_t *>(pref8);
  const __m256i laneStep = _mm256_slli_epi32(_mm256_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7), NPELL2);
  const __m256i pitchv = _mm256_set1_epi32(rpitch);
  const __m256i tv = _mm256_set1_epi32(time256);
  const __m256i rnd = _mm256_set1_epi32(128);
  const int widthN = width & ~7;
  for (int h = 0; h < height; h++) {
    for (int w = 0; w < widthN; w += 8) {
      const __m256i vx = _mm256_srai_epi32(_mm256_add_epi32(_mm256_mullo_epi32(_mm256_cvtepi16_epi32(LoadV8(VXFull + w)), tv), rnd), 8);
      const __m256i vy = _mm256_srai_epi32(_mm256_add_epi32(_mm256_mullo_epi32(_mm256_cvtepi16_epi32(LoadV8(VYFull + w)), tv), rnd), 8);
      const __m256i adr = _mm256_add_epi32(_mm256_add_epi32(_mm256_mullo_epi32(vy, pitchv), vx), _mm256_add_epi32(_mm256_set1_epi32(w << NPELL2), laneStep));
      Store8(pdst + w, Fetch<pixel_t, NPELL2>(pref, adr, laneStep));
    }
    for (int w = widthN; w < width; w++) {
      const int vx = (VXFull[w] * time256 + 128) >> 8;
      const int vy = (VYFull[w] * time256 + 128) >> 8;
      pdst[w] = pref[vy * rpitch + vx + (w << NPELL2)];
    }
    pref += rpitch << NPELL2;
    pdst += dpitch;
    VXFull += VXPitch;
    VYFull += VYPitch;
  }
}

#define FLOW_FETCH_INSTANTIATE(pixel_t, NPELL2) template void FlowFetch_avx2<pixel_t, NPELL2>(uint8_t *, int, const uint8_t *, int,   const short *, int, const short *, int, int, int, int);
FLOW_FETCH_INSTANTIATE(uint8_t, 0)
FLOW_FETCH_INSTANTIATE(uint8_t, 1)
FLOW_FETCH_INSTANTIATE(uint8_t, 2)
FLOW_FETCH_INSTANTIATE(uint16_t, 0)
FLOW_FETCH_INSTANTIATE(uint16_t, 1)
FLOW_FETCH_INSTANTIATE(uint16_t, 2)
