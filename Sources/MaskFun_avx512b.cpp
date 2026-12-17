// AVX-512 (BASE: F, CD, BW, DQ, VL) flow interpolation kernels (FlowInter, FlowInterExtra, FlowInterSimple;
// see MaskFun.hpp for the C, MaskFun_avx2.cpp for the AVX2 version)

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

// 8 and 16 bit pixels, 16 pixels per step in 32 bit lanes; the same results as the C kernels:
// - the vector scaling (v * t) >> 8, the addresses vy * pitch + vx + (x << pel) as in C;
// - the fetch: consecutive addresses (in the pel step) one load, else a gather (reads up to 3 bytes past the pixel:
//   the reference planes are Avisynth frames (super / finest) with padding). A 32 pixel window with vpermt2d was
//   measured in 2.7.50: 4-11 % slower than the gather;
// - the blend in float, the operations of the C in the same order (see MaskFun.hpp), rounded half up.
// The row tail (width % 16) is done by the C kernel on the remaining columns.

// The float operations must be the same as in the C (separate multiply and add). The file is built with FMA
// allowed: no contraction, also for the C kernels included below (the row tails).
#if defined(__clang__)
#pragma clang fp contract(off)
#elif defined(__GNUC__)
#pragma GCC optimize("fp-contract=off")
#endif

#include "MaskFun.h" // includes MaskFun.hpp (the C kernels, used for the row tails)
#include "def.h"

#ifdef INTEL_INTRINSICS_AVX512 // x64 builds with a compiler supporting AVX-512 (types.h); empty otherwise
#include <immintrin.h>

// 16 pixels from p widened to 32 bit lanes
template<typename pixel_t>
static MV_FORCEINLINE __m512i Load16(const pixel_t *p)
{
  if constexpr (sizeof(pixel_t) == 1)
    return _mm512_cvtepu8_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i *>(p)));
  else
    return _mm512_cvtepu16_epi32(_mm256_loadu_si256(reinterpret_cast<const __m256i *>(p)));
}

// 16 pixels at the addresses adr (pixel units)
template<typename pixel_t, int NPELL2>
static MV_FORCEINLINE __m512i Fetch(const pixel_t *p, __m512i adr, __m512i laneStep)
{
  const int a0 = _mm_cvtsi128_si32(_mm512_castsi512_si128(adr));
  const __m512i expect = _mm512_add_epi32(_mm512_set1_epi32(a0), laneStep);
  const __m512i pixmask = _mm512_set1_epi32(sizeof(pixel_t) == 1 ? 0xFF : 0xFFFF);
  if (_mm512_cmpeq_epi32_mask(adr, expect) == 0xFFFF) {
    // consecutive in the pel step: one load (pel 2 and 4: the wanted pixel is the low part of the 32 bit lane)
    if constexpr (NPELL2 == 0)
      return Load16(p + a0);
    else if constexpr (sizeof(pixel_t) == 1 && NPELL2 == 1) // bytes 0, 2, .., 30: as 16 bit words, the low byte
      return _mm512_and_si512(_mm512_cvtepu16_epi32(_mm256_loadu_si256(reinterpret_cast<const __m256i *>(p + a0))), pixmask);
    else if constexpr (sizeof(pixel_t) == 1 && NPELL2 == 2) // bytes 0, 4, .., 60: the low byte of each 32 bit lane
      return _mm512_and_si512(_mm512_loadu_si512(p + a0), pixmask);
    else if constexpr (sizeof(pixel_t) == 2 && NPELL2 == 1) // words 0, 2, .., 30: the low word of each 32 bit lane
      return _mm512_and_si512(_mm512_loadu_si512(p + a0), pixmask);
  }
  return _mm512_and_si512(_mm512_i32gather_epi32(adr, reinterpret_cast<const int *>(p), (int)sizeof(pixel_t)), pixmask);
}

// 16 results (0..65535 in 32 bit lanes) to pixels (unsigned saturation, the results are in range)
template<typename pixel_t>
static MV_FORCEINLINE void Store16(pixel_t *dst, __m512i q)
{
  if constexpr (sizeof(pixel_t) == 1)
    _mm_storeu_si128(reinterpret_cast<__m128i *>(dst), _mm512_cvtusepi32_epi8(q));
  else
    _mm256_storeu_si256(reinterpret_cast<__m256i *>(dst), _mm512_cvtusepi32_epi16(q));
}

// the mask 0..255 as m / 255; the result rounded half up
static MV_FORCEINLINE __m512 MaskF32(__m512i m) { return _mm512_mul_ps(_mm512_cvtepi32_ps(m), _mm512_set1_ps(1.0f / 255.0f)); }
static MV_FORCEINLINE __m512i RoundHalfUp(__m512 v) { return _mm512_cvttps_epi32(_mm512_add_ps(v, _mm512_set1_ps(0.5f))); }

// the vector component scaled to the intermediate time: (v * t) >> 8 (arithmetic shift, as the C)
static MV_FORCEINLINE __m512i ScaleVec(const short *v, __m512i t)
{
  return _mm512_srai_epi32(_mm512_mullo_epi32(_mm512_cvtepi16_epi32(_mm256_loadu_si256(reinterpret_cast<const __m256i *>(v))), t), 8);
}
static MV_FORCEINLINE __m512i LoadMask(const uint8_t *m)
{
  return _mm512_cvtepu8_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i *>(m)));
}

// the common setup of a kernel: pixel pitches, the lane positions (x << pel)
#define FLOW_AVX512_SETUP \
  const int dpitch = dst_pitch / (int)sizeof(pixel_t); \
  const int rpitch = ref_pitch / (int)sizeof(pixel_t); \
  pixel_t *pdst = reinterpret_cast<pixel_t *>(pdst8); \
  const pixel_t *prefB = reinterpret_cast<const pixel_t *>(prefB8); \
  const pixel_t *prefF = reinterpret_cast<const pixel_t *>(prefF8); \
  const __m512i laneStep = _mm512_slli_epi32(_mm512_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15), NPELL2); \
  const __m512i pitchv = _mm512_set1_epi32(rpitch); \
  const __m512i tF = _mm512_set1_epi32(time256); \
  const __m512i tB = _mm512_set1_epi32(256 - time256); \
  const float time256_f = time256 / 256.0f; /* as the C */ \
  const __m512 tf = _mm512_set1_ps(time256_f); \
  const __m512 itf = _mm512_set1_ps(1.0f - time256_f); \
  const __m512 one = _mm512_set1_ps(1.0f); \
  const int width16 = width & ~15;

// the C kernel on the columns width16.. (the pointers moved to that column)
#define FLOW_AVX512_TAIL(cfunc, ...) \
  if (width16 < width) \
    cfunc<pixel_t, NPELL2>(pdst8 + width16 * sizeof(pixel_t), dst_pitch, \
      prefB8 + (width16 << NPELL2) * sizeof(pixel_t), prefF8 + (width16 << NPELL2) * sizeof(pixel_t), ref_pitch, \
      VXFullB + width16, VXFullF + width16, VYFullB + width16, VYFullF + width16, MaskB + width16, MaskF + width16, \
      VPitch, width - width16, height, time256 __VA_ARGS__);

#define FLOW_ADR(vy, vx, t) _mm512_add_epi32(_mm512_add_epi32(_mm512_mullo_epi32(ScaleVec((vy) + w, t), pitchv), ScaleVec((vx) + w, t)), pos)

template<typename pixel_t, int NPELL2>
void FlowInterSimple_avx512b(
  uint8_t *pdst8, int dst_pitch, const uint8_t *prefB8, const uint8_t *prefF8, int ref_pitch,
  short *VXFullB, short *VXFullF, short *VYFullB, short *VYFullF, uint8_t *MaskB, uint8_t *MaskF,
  int VPitch, int width, int height, int time256)
{
  FLOW_AVX512_SETUP
  const uint8_t *mB = MaskB, *mFp = MaskF;
  const short *vxB = VXFullB, *vyB = VYFullB, *vxF = VXFullF, *vyF = VYFullF;
  for (int h = 0; h < height; h++)
  {
    for (int w = 0; w < width16; w += 16) {
      const __m512i pos = _mm512_add_epi32(_mm512_set1_epi32(w << NPELL2), laneStep);
      const __m512 fF = _mm512_cvtepi32_ps(Fetch<pixel_t, NPELL2>(prefF, FLOW_ADR(vyF, vxF, tF), laneStep));
      const __m512 fB = _mm512_cvtepi32_ps(Fetch<pixel_t, NPELL2>(prefB, FLOW_ADR(vyB, vxB, tB), laneStep));
      const __m512 mFf = MaskF32(LoadMask(mFp + w)), mBf = MaskF32(LoadMask(mB + w));
      __m512i q;
      if (time256 == 128) {
        // ((F + B) + (B - F) * (mF - mB)) * 0.5
        q = RoundHalfUp(_mm512_mul_ps(_mm512_add_ps(_mm512_add_ps(fF, fB), _mm512_mul_ps(_mm512_sub_ps(fB, fF), _mm512_sub_ps(mFf, mBf))), _mm512_set1_ps(0.5f)));
      }
      else {
        const __m512 p1 = _mm512_add_ps(_mm512_mul_ps(fF, _mm512_sub_ps(one, mFf)), _mm512_mul_ps(fB, mFf));
        const __m512 p2 = _mm512_add_ps(_mm512_mul_ps(fB, _mm512_sub_ps(one, mBf)), _mm512_mul_ps(fF, mBf));
        q = RoundHalfUp(_mm512_add_ps(_mm512_mul_ps(p1, itf), _mm512_mul_ps(p2, tf)));
      }
      Store16(pdst + w, q);
    }
    pdst += dpitch;
    prefB += rpitch << NPELL2;
    prefF += rpitch << NPELL2;
    vxB += VPitch; vyB += VPitch; vxF += VPitch; vyF += VPitch;
    mB += VPitch; mFp += VPitch;
  }
  FLOW_AVX512_TAIL(FlowInterSimple_NPel, )
}

template<typename pixel_t, int NPELL2>
void FlowInter_avx512b(
  uint8_t *pdst8, int dst_pitch, const uint8_t *prefB8, const uint8_t *prefF8, int ref_pitch,
  short *VXFullB, short *VXFullF, short *VYFullB, short *VYFullF, uint8_t *MaskB, uint8_t *MaskF,
  int VPitch, int width, int height, int time256)
{
  FLOW_AVX512_SETUP
  const uint8_t *mB = MaskB, *mFp = MaskF;
  const short *vxB = VXFullB, *vyB = VYFullB, *vxF = VXFullF, *vyF = VYFullF;
  for (int h = 0; h < height; h++)
  {
    for (int w = 0; w < width16; w += 16) {
      const __m512i pos = _mm512_add_epi32(_mm512_set1_epi32(w << NPELL2), laneStep);
      const __m512 fF = _mm512_cvtepi32_ps(Fetch<pixel_t, NPELL2>(prefF, FLOW_ADR(vyF, vxF, tF), laneStep));
      const __m512 fB = _mm512_cvtepi32_ps(Fetch<pixel_t, NPELL2>(prefB, FLOW_ADR(vyB, vxB, tB), laneStep));
      const __m512 fF0 = _mm512_cvtepi32_ps(Fetch<pixel_t, NPELL2>(prefF, pos, laneStep)); // zero vector
      const __m512 fB0 = _mm512_cvtepi32_ps(Fetch<pixel_t, NPELL2>(prefB, pos, laneStep));
      const __m512 mFf = MaskF32(LoadMask(mFp + w)), mBf = MaskF32(LoadMask(mB + w));
      const __m512 a = _mm512_sub_ps(one, mFf), c = _mm512_sub_ps(one, mBf);
      const __m512 x1 = _mm512_add_ps(_mm512_mul_ps(fB, c), _mm512_mul_ps(mBf, fF0));
      const __m512 x2 = _mm512_add_ps(_mm512_mul_ps(fF, a), _mm512_mul_ps(mFf, fB0));
      const __m512 sF = _mm512_add_ps(_mm512_mul_ps(fF, a), _mm512_mul_ps(mFf, x1));
      const __m512 sB = _mm512_add_ps(_mm512_mul_ps(fB, c), _mm512_mul_ps(mBf, x2));
      Store16(pdst + w, RoundHalfUp(_mm512_add_ps(_mm512_mul_ps(sF, itf), _mm512_mul_ps(sB, tf))));
    }
    pdst += dpitch;
    prefB += rpitch << NPELL2;
    prefF += rpitch << NPELL2;
    vxB += VPitch; vyB += VPitch; vxF += VPitch; vyF += VPitch;
    mB += VPitch; mFp += VPitch;
  }
  FLOW_AVX512_TAIL(FlowInter_NPel, )
}

template<typename pixel_t, int NPELL2>
void FlowInterExtra_avx512b(
  uint8_t *pdst8, int dst_pitch, const uint8_t *prefB8, const uint8_t *prefF8, int ref_pitch,
  short *VXFullB, short *VXFullF, short *VYFullB, short *VYFullF, uint8_t *MaskB, uint8_t *MaskF,
  int VPitch, int width, int height, int time256,
  short *VXFullBB, short *VXFullFF, short *VYFullBB, short *VYFullFF)
{
  FLOW_AVX512_SETUP
  const uint8_t *mB = MaskB, *mFp = MaskF;
  const short *vxB = VXFullB, *vyB = VYFullB, *vxF = VXFullF, *vyF = VYFullF;
  const short *vxBB = VXFullBB, *vyBB = VYFullBB, *vxFF = VXFullFF, *vyFF = VYFullFF;
  for (int h = 0; h < height; h++)
  {
    for (int w = 0; w < width16; w += 16) {
      const __m512i pos = _mm512_add_epi32(_mm512_set1_epi32(w << NPELL2), laneStep);
      const __m512i F = Fetch<pixel_t, NPELL2>(prefF, FLOW_ADR(vyF, vxF, tF), laneStep);
      const __m512i FF = Fetch<pixel_t, NPELL2>(prefF, FLOW_ADR(vyFF, vxFF, tF), laneStep);
      const __m512i B = Fetch<pixel_t, NPELL2>(prefB, FLOW_ADR(vyB, vxB, tB), laneStep);
      const __m512i BB = Fetch<pixel_t, NPELL2>(prefB, FLOW_ADR(vyBB, vxBB, tB), laneStep);
      const __m512i minfb = _mm512_min_epi32(F, B);
      const __m512i maxfb = _mm512_max_epi32(F, B);
      // Median3r(minfb, x, maxfb) with minfb <= maxfb: x clamped to [minfb, maxfb]
      const __m512i medBB = _mm512_min_epi32(_mm512_max_epi32(BB, minfb), maxfb);
      const __m512i medFF = _mm512_min_epi32(_mm512_max_epi32(FF, minfb), maxfb);
      const __m512 mFf = MaskF32(LoadMask(mFp + w)), mBf = MaskF32(LoadMask(mB + w));
      const __m512 sF = _mm512_add_ps(_mm512_mul_ps(_mm512_cvtepi32_ps(medBB), mFf), _mm512_mul_ps(_mm512_cvtepi32_ps(F), _mm512_sub_ps(one, mFf)));
      const __m512 sB = _mm512_add_ps(_mm512_mul_ps(_mm512_cvtepi32_ps(medFF), mBf), _mm512_mul_ps(_mm512_cvtepi32_ps(B), _mm512_sub_ps(one, mBf)));
      Store16(pdst + w, RoundHalfUp(_mm512_add_ps(_mm512_mul_ps(sF, itf), _mm512_mul_ps(sB, tf))));
    }
    pdst += dpitch;
    prefB += rpitch << NPELL2;
    prefF += rpitch << NPELL2;
    vxB += VPitch; vyB += VPitch; vxF += VPitch; vyF += VPitch;
    vxBB += VPitch; vyBB += VPitch; vxFF += VPitch; vyFF += VPitch;
    mB += VPitch; mFp += VPitch;
  }
  FLOW_AVX512_TAIL(FlowInterExtra_NPel, , VXFullBB + width16, VXFullFF + width16, VYFullBB + width16, VYFullFF + width16)
}

#define FLOW_AVX512_INSTANTIATE(pixel_t, NPELL2) \
template void FlowInterSimple_avx512b<pixel_t, NPELL2>(uint8_t *, int, const uint8_t *, const uint8_t *, int, \
  short *, short *, short *, short *, uint8_t *, uint8_t *, int, int, int, int); \
template void FlowInter_avx512b<pixel_t, NPELL2>(uint8_t *, int, const uint8_t *, const uint8_t *, int, \
  short *, short *, short *, short *, uint8_t *, uint8_t *, int, int, int, int); \
template void FlowInterExtra_avx512b<pixel_t, NPELL2>(uint8_t *, int, const uint8_t *, const uint8_t *, int, \
  short *, short *, short *, short *, uint8_t *, uint8_t *, int, int, int, int, short *, short *, short *, short *);

FLOW_AVX512_INSTANTIATE(uint8_t, 0)
FLOW_AVX512_INSTANTIATE(uint8_t, 1)
FLOW_AVX512_INSTANTIATE(uint8_t, 2)
FLOW_AVX512_INSTANTIATE(uint16_t, 0)
FLOW_AVX512_INSTANTIATE(uint16_t, 1)
FLOW_AVX512_INSTANTIATE(uint16_t, 2)

static MV_FORCEINLINE __m256i LoadV16(const short *v) { return _mm256_loadu_si256(reinterpret_cast<const __m256i *>(v)); }

// MFlow fetch mode (see MVFlow::Fetch_NPel): pdst[x] = pref[vy * pitch + vx + (x << pel)],
// vx = (VX * t + 128) >> 8 (arithmetic shift, as the C). The row tail (width % 16) in C.
template<typename pixel_t, int NPELL2>
void FlowFetch_avx512b(uint8_t *pdst8, int dst_pitch, const uint8_t *pref8, int ref_pitch,
  const short *VXFull, int VXPitch, const short *VYFull, int VYPitch, int width, int height, int time256)
{
  const int dpitch = dst_pitch / (int)sizeof(pixel_t);
  const int rpitch = ref_pitch / (int)sizeof(pixel_t);
  pixel_t *pdst = reinterpret_cast<pixel_t *>(pdst8);
  const pixel_t *pref = reinterpret_cast<const pixel_t *>(pref8);
  const __m512i laneStep = _mm512_slli_epi32(_mm512_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15), NPELL2);
  const __m512i pitchv = _mm512_set1_epi32(rpitch);
  const __m512i tv = _mm512_set1_epi32(time256);
  const __m512i rnd = _mm512_set1_epi32(128);
  const int widthN = width & ~15;
  for (int h = 0; h < height; h++) {
    for (int w = 0; w < widthN; w += 16) {
      const __m512i vx = _mm512_srai_epi32(_mm512_add_epi32(_mm512_mullo_epi32(_mm512_cvtepi16_epi32(LoadV16(VXFull + w)), tv), rnd), 8);
      const __m512i vy = _mm512_srai_epi32(_mm512_add_epi32(_mm512_mullo_epi32(_mm512_cvtepi16_epi32(LoadV16(VYFull + w)), tv), rnd), 8);
      const __m512i adr = _mm512_add_epi32(_mm512_add_epi32(_mm512_mullo_epi32(vy, pitchv), vx), _mm512_add_epi32(_mm512_set1_epi32(w << NPELL2), laneStep));
      Store16(pdst + w, Fetch<pixel_t, NPELL2>(pref, adr, laneStep));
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

#define FLOW_FETCH_INSTANTIATE(pixel_t, NPELL2) template void FlowFetch_avx512b<pixel_t, NPELL2>(uint8_t *, int, const uint8_t *, int,   const short *, int, const short *, int, int, int, int);
FLOW_FETCH_INSTANTIATE(uint8_t, 0)
FLOW_FETCH_INSTANTIATE(uint8_t, 1)
FLOW_FETCH_INSTANTIATE(uint8_t, 2)
FLOW_FETCH_INSTANTIATE(uint16_t, 0)
FLOW_FETCH_INSTANTIATE(uint16_t, 1)
FLOW_FETCH_INSTANTIATE(uint16_t, 2)

// MFlowBlur (see FlowBlurPixel in MaskFun.hpp, the C): per pixel the centre and m samples per side, at the steps
// v * blur256 / m, m = max(|vx|, |vy|) * blur256 / (256 * prec). In SIMD a lane group loops up to its largest m,
// the lanes past their own m are masked off (the upsized vector field is smooth: the counts of the neighbours
// are close). The integer divisions as in C (truncation, the signed ones toward zero): float quotient, then
// corrected by the remainder, exact while the dividends are below 2^24 (the sum can be larger: its quotient is
// below 65536, the float estimate is still within 1). A lane group with a scaled vector component of 2^24 or
// more is done by the C code, as the row tail (a guard only: blur is limited to 200 %, blur256 <= 256, and
// |v| <= 32767, so |v * blur256| < 2^24).

// q = a / d for a >= 0, d > 0 (see above)
static MV_FORCEINLINE __m512i DivU(__m512i a, __m512i d)
{
  const __m512i one = _mm512_set1_epi32(1);
  __m512i q = _mm512_cvttps_epi32(_mm512_div_ps(_mm512_cvtepi32_ps(a), _mm512_cvtepi32_ps(d)));
  const __m512i r = _mm512_sub_epi32(a, _mm512_mullo_epi32(q, d));
  q = _mm512_mask_sub_epi32(q, _mm512_cmplt_epi32_mask(r, _mm512_setzero_si512()), q, one); // estimate 1 too large
  q = _mm512_mask_add_epi32(q, _mm512_cmpge_epi32_mask(r, d), q, one);                      // estimate 1 too small
  return q;
}
// a / d truncated toward zero (C), d > 0
static MV_FORCEINLINE __m512i DivS(__m512i a, __m512i d)
{
  const __m512i q = DivU(_mm512_abs_epi32(a), d);
  return _mm512_mask_sub_epi32(q, _mm512_cmplt_epi32_mask(a, _mm512_setzero_si512()), _mm512_setzero_si512(), q);
}

// the samples of one side: sum += p[(vy >> 8) * pitch + (vx >> 8) + base] at m steps, cnt += m
template<typename pixel_t>
static MV_FORCEINLINE void BlurSide(const pixel_t *p, __m512i base, __m512i pitchv, __m512i mdiv,
  __m512i vx0, __m512i vy0, __m512i a, __m512i &sum, __m512i &cnt)
{
  const __m512i m = DivU(a, mdiv); // (a / prec) >> 8
  const int mmax = _mm512_reduce_max_epi32(m);
  if (mmax == 0)
    return;
  const __m512i one = _mm512_set1_epi32(1);
  const __m512i mm = _mm512_max_epi32(m, one); // the lanes with m == 0 have no samples
  const __m512i sx = DivS(vx0, mm);
  const __m512i sy = DivS(vy0, mm);
  const __m512i pixmask = _mm512_set1_epi32(sizeof(pixel_t) == 1 ? 0xFF : 0xFFFF);
  __m512i vx = sx, vy = sy;
  for (int i = 0; i < mmax; i++) {
    const __mmask16 k = _mm512_cmpgt_epi32_mask(m, _mm512_set1_epi32(i)); // the lanes with i < m
    const __m512i adr = _mm512_add_epi32(_mm512_add_epi32(_mm512_mullo_epi32(_mm512_srai_epi32(vy, 8), pitchv), _mm512_srai_epi32(vx, 8)), base);
    const __m512i g = _mm512_mask_i32gather_epi32(_mm512_setzero_si512(), k, adr, reinterpret_cast<const int *>(p), (int)sizeof(pixel_t));
    sum = _mm512_add_epi32(sum, _mm512_and_si512(g, pixmask));
    vx = _mm512_add_epi32(vx, sx);
    vy = _mm512_add_epi32(vy, sy);
  }
  cnt = _mm512_add_epi32(cnt, m);
}

template<typename pixel_t, int NPELL2>
void FlowBlur_avx512b(uint8_t *pdst8, int dst_pitch, const uint8_t *pref8, int ref_pitch,
  const short *VXFullB, const short *VXFullF, const short *VYFullB, const short *VYFullF,
  int VPitch, int width, int height, int blur256, int prec)
{
  const int dpitch = dst_pitch / (int)sizeof(pixel_t);
  const int rpitch = ref_pitch / (int)sizeof(pixel_t);
  pixel_t *pdst = reinterpret_cast<pixel_t *>(pdst8);
  const pixel_t *pref = reinterpret_cast<const pixel_t *>(pref8);
  const __m512i laneStep = _mm512_slli_epi32(_mm512_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15), NPELL2);
  const __m512i pitchv = _mm512_set1_epi32(rpitch);
  const __m512i blurv = _mm512_set1_epi32(blur256);
  const __m512i mdiv = _mm512_set1_epi32(256 * prec); // (a / prec) >> 8 == a / (256 * prec) for a >= 0
  const __m512i big = _mm512_set1_epi32((1 << 24) - 1);
  // prec out of the range of the SIMD division: all in C
  const int widthN = (prec >= 1 && prec < (1 << 15)) ? (width & ~15) : 0;
  for (int h = 0; h < height; h++) {
    for (int w = 0; w < widthN; w += 16) {
      const __m512i vxF0 = _mm512_mullo_epi32(_mm512_cvtepi16_epi32(LoadV16(VXFullF + w)), blurv);
      const __m512i vyF0 = _mm512_mullo_epi32(_mm512_cvtepi16_epi32(LoadV16(VYFullF + w)), blurv);
      const __m512i vxB0 = _mm512_mullo_epi32(_mm512_cvtepi16_epi32(LoadV16(VXFullB + w)), blurv);
      const __m512i vyB0 = _mm512_mullo_epi32(_mm512_cvtepi16_epi32(LoadV16(VYFullB + w)), blurv);
      const __m512i aF = _mm512_max_epi32(_mm512_abs_epi32(vxF0), _mm512_abs_epi32(vyF0));
      const __m512i aB = _mm512_max_epi32(_mm512_abs_epi32(vxB0), _mm512_abs_epi32(vyB0));
      if (_mm512_cmpgt_epi32_mask(_mm512_max_epi32(aF, aB), big) != 0) { // outside the exact float division
        for (int x = w; x < w + 16; x++)
          pdst[x] = FlowBlurPixel<pixel_t, NPELL2>(pref, rpitch, x, VXFullF[x], VYFullF[x], VXFullB[x], VYFullB[x], blur256, prec);
        continue;
      }
      const __m512i base = _mm512_add_epi32(_mm512_set1_epi32(w << NPELL2), laneStep);
      __m512i sum = Fetch<pixel_t, NPELL2>(pref, base, laneStep); // the centre
      __m512i cnt = _mm512_set1_epi32(1);
      BlurSide(pref, base, pitchv, mdiv, vxF0, vyF0, aF, sum, cnt); // forward
      BlurSide(pref, base, pitchv, mdiv, vxB0, vyB0, aB, sum, cnt); // backward
      Store16(pdst + w, DivU(_mm512_add_epi32(sum, _mm512_srli_epi32(cnt, 1)), cnt)); // rounded average
    }
    for (int x = widthN; x < width; x++)
      pdst[x] = FlowBlurPixel<pixel_t, NPELL2>(pref, rpitch, x, VXFullF[x], VYFullF[x], VXFullB[x], VYFullB[x], blur256, prec);
    pdst += dpitch;
    pref += rpitch << NPELL2;
    VXFullB += VPitch; VYFullB += VPitch; VXFullF += VPitch; VYFullF += VPitch;
  }
}

#define FLOW_BLUR_INSTANTIATE(pixel_t, NPELL2) \
template void FlowBlur_avx512b<pixel_t, NPELL2>(uint8_t *, int, const uint8_t *, int, \
  const short *, const short *, const short *, const short *, int, int, int, int, int);
FLOW_BLUR_INSTANTIATE(uint8_t, 0)
FLOW_BLUR_INSTANTIATE(uint8_t, 1)
FLOW_BLUR_INSTANTIATE(uint8_t, 2)
FLOW_BLUR_INSTANTIATE(uint16_t, 0)
FLOW_BLUR_INSTANTIATE(uint16_t, 1)
FLOW_BLUR_INSTANTIATE(uint16_t, 2)

#endif // INTEL_INTRINSICS_AVX512
