// MDegrain1-6, MDegrainN, overlaps: AVX2 kernels for 32 bit float and 16 bit float (half) sources (MDegrain_float.h).
// The source type by a loader class: float, or half widened in the register by F16C (vcvtph2ps, exact).
// The float operations are the ones of the C kernels in the same order, separate multiply and add: this file is
// built with FMA allowed, contraction is off (also for the scalar tails). 8 samples per step, then 4, the rest
// scalar: exactly the block width is read and written.

// This program is free software; you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation; either version 2 of the License, or
// (at your option) any later version.

#if defined(__clang__)
#pragma clang fp contract(off)
#elif defined(__GNUC__)
#pragma GCC optimize("fp-contract=off")
#endif

#include "MDegrain_float.h"
#include "BlockSizes.h"
#include "float16.h"
#include <immintrin.h>
#include <map>
#include <tuple>

// F16C is not in the GCC / Clang AVX2 flags (-mavx2 -mfma): enabled by a function attribute on every function
// that inlines a half load. MSVC, clang-cl /arch:AVX2: included.
#if defined(__GNUC__) || defined(__clang__)
#define MV_TARGET_F16C __attribute__((target("f16c")))
#else
#define MV_TARGET_F16C
#endif

struct LoadFloat {
  static MV_FORCEINLINE __m256 load8(const BYTE *p, int x) { return _mm256_loadu_ps(reinterpret_cast<const float *>(p) + x); }
  static MV_FORCEINLINE __m128 load4(const BYTE *p, int x) { return _mm_loadu_ps(reinterpret_cast<const float *>(p) + x); }
  static MV_FORCEINLINE float load1(const BYTE *p, int x) { return reinterpret_cast<const float *>(p)[x]; }
};
struct LoadHalf {
  MV_TARGET_F16C static MV_FORCEINLINE __m256 load8(const BYTE *p, int x) {
    return _mm256_cvtph_ps(_mm_loadu_si128(reinterpret_cast<const __m128i *>(reinterpret_cast<const uint16_t *>(p) + x)));
  }
  MV_TARGET_F16C static MV_FORCEINLINE __m128 load4(const BYTE *p, int x) {
    return _mm_cvtph_ps(_mm_loadl_epi64(reinterpret_cast<const __m128i *>(reinterpret_cast<const uint16_t *>(p) + x)));
  }
  static MV_FORCEINLINE float load1(const BYTE *p, int x) { return half_to_float(reinterpret_cast<const uint16_t *>(p)[x]); }
};

// As Degrain1to6_float_C: val = src * WSrc; val += refF * WRefF + refB * WRefB (per level); dst = val * (1/256)
template<class L, int level>
MV_TARGET_F16C
static void Degrain1to6_float_avx2(BYTE *pDst, int WidthHeightForC, int nDstPitch, const BYTE *pSrc, int nSrcPitch,
  const BYTE *pRefB[MAX_DEGRAIN], int BPitch[MAX_DEGRAIN], const BYTE *pRefF[MAX_DEGRAIN], int FPitch[MAX_DEGRAIN],
  int WSrc, int WRefB[MAX_DEGRAIN], int WRefF[MAX_DEGRAIN])
{
  const int blockWidth = (WidthHeightForC >> 16);
  const int blockHeight = (WidthHeightForC & 0xFFFF);
  const float scaleback = 1.0f / (1 << DEGRAIN_WEIGHT_BITS);
  const float ws = (float)WSrc;
  float wf[MAX_DEGRAIN], wb[MAX_DEGRAIN];
  for (int k = 0; k < level; k++) { wf[k] = (float)WRefF[k]; wb[k] = (float)WRefB[k]; }
  for (int h = 0; h < blockHeight; h++)
  {
    float *dst = reinterpret_cast<float *>(pDst);
    int x = 0;
    for (; x + 8 <= blockWidth; x += 8) {
      __m256 val = _mm256_mul_ps(L::load8(pSrc, x), _mm256_set1_ps(ws));
      for (int k = 0; k < level; k++)
        val = _mm256_add_ps(val, _mm256_add_ps(_mm256_mul_ps(L::load8(pRefF[k], x), _mm256_set1_ps(wf[k])),
          _mm256_mul_ps(L::load8(pRefB[k], x), _mm256_set1_ps(wb[k]))));
      _mm256_storeu_ps(dst + x, _mm256_mul_ps(val, _mm256_set1_ps(scaleback)));
    }
    if (x + 4 <= blockWidth) {
      __m128 val = _mm_mul_ps(L::load4(pSrc, x), _mm_set1_ps(ws));
      for (int k = 0; k < level; k++)
        val = _mm_add_ps(val, _mm_add_ps(_mm_mul_ps(L::load4(pRefF[k], x), _mm_set1_ps(wf[k])),
          _mm_mul_ps(L::load4(pRefB[k], x), _mm_set1_ps(wb[k]))));
      _mm_storeu_ps(dst + x, _mm_mul_ps(val, _mm_set1_ps(scaleback)));
      x += 4;
    }
    for (; x < blockWidth; x++) {
      float val = L::load1(pSrc, x) * ws;
      for (int k = 0; k < level; k++)
        val += L::load1(pRefF[k], x) * wf[k] + L::load1(pRefB[k], x) * wb[k];
      dst[x] = val * scaleback;
    }
    pDst += nDstPitch;
    pSrc += nSrcPitch;
    for (int k = 0; k < level; k++) {
      pRefB[k] += BPitch[k];
      pRefF[k] += FPitch[k];
    }
  }
}

Denoise1to6Function* get_degrain1to6_float_avx2(int level, bool half)
{
  switch (level) {
  case 1: return half ? Degrain1to6_float_avx2<LoadHalf, 1> : Degrain1to6_float_avx2<LoadFloat, 1>;
  case 2: return half ? Degrain1to6_float_avx2<LoadHalf, 2> : Degrain1to6_float_avx2<LoadFloat, 2>;
  case 3: return half ? Degrain1to6_float_avx2<LoadHalf, 3> : Degrain1to6_float_avx2<LoadFloat, 3>;
  case 4: return half ? Degrain1to6_float_avx2<LoadHalf, 4> : Degrain1to6_float_avx2<LoadFloat, 4>;
  case 5: return half ? Degrain1to6_float_avx2<LoadHalf, 5> : Degrain1to6_float_avx2<LoadFloat, 5>;
  case 6: return half ? Degrain1to6_float_avx2<LoadHalf, 6> : Degrain1to6_float_avx2<LoadFloat, 6>;
  default: return nullptr;
  }
}

// As DegrainN_C<float>: val = src * W0 + 0; val += ref_b * W1 + ref_f * W2 (per radius); dst = val * (1/256)
template<class L, int blockWidth, int blockHeight>
MV_TARGET_F16C
static void DegrainN_float_avx2(BYTE *pDst, int nDstPitch, const BYTE *pSrc, int nSrcPitch,
  const BYTE *pRef[], int Pitch[], int Wall[], int trad)
{
  const float scaleback = 1.0f / (1 << DEGRAIN_WEIGHT_BITS);
  for (int h = 0; h < blockHeight; ++h)
  {
    float *dst = reinterpret_cast<float *>(pDst);
    int x = 0;
    for (; x + 8 <= blockWidth; x += 8) {
      __m256 val = _mm256_add_ps(_mm256_mul_ps(L::load8(pSrc, x), _mm256_set1_ps((float)Wall[0])), _mm256_setzero_ps());
      for (int k = 0; k < trad; ++k)
        val = _mm256_add_ps(val, _mm256_add_ps(_mm256_mul_ps(L::load8(pRef[k * 2], x), _mm256_set1_ps((float)Wall[k * 2 + 1])),
          _mm256_mul_ps(L::load8(pRef[k * 2 + 1], x), _mm256_set1_ps((float)Wall[k * 2 + 2]))));
      _mm256_storeu_ps(dst + x, _mm256_mul_ps(val, _mm256_set1_ps(scaleback)));
    }
    if constexpr (blockWidth % 8 >= 4) {
      __m128 val = _mm_add_ps(_mm_mul_ps(L::load4(pSrc, x), _mm_set1_ps((float)Wall[0])), _mm_setzero_ps());
      for (int k = 0; k < trad; ++k)
        val = _mm_add_ps(val, _mm_add_ps(_mm_mul_ps(L::load4(pRef[k * 2], x), _mm_set1_ps((float)Wall[k * 2 + 1])),
          _mm_mul_ps(L::load4(pRef[k * 2 + 1], x), _mm_set1_ps((float)Wall[k * 2 + 2]))));
      _mm_storeu_ps(dst + x, _mm_mul_ps(val, _mm_set1_ps(scaleback)));
      x += 4;
    }
    for (; x < blockWidth; x++) {
      float val = L::load1(pSrc, x) * (float)Wall[0] + 0.0f;
      for (int k = 0; k < trad; ++k)
        val += L::load1(pRef[k * 2], x) * (float)Wall[k * 2 + 1] + L::load1(pRef[k * 2 + 1], x) * (float)Wall[k * 2 + 2];
      dst[x] = val * scaleback;
    }
    pDst += nDstPitch;
    pSrc += nSrcPitch;
    for (int k = 0; k < trad; ++k) {
      pRef[k * 2] += Pitch[k * 2];
      pRef[k * 2 + 1] += Pitch[k * 2 + 1];
    }
  }
}

DegrainNFloatFunction* get_degrainN_float_avx2(int blockWidth, int blockHeight, bool half)
{
  std::map<std::tuple<int, int, bool>, DegrainNFloatFunction*> func;
  using std::make_tuple;
#define MAKE_FN(x, y) \
  func[make_tuple(x, y, false)] = DegrainN_float_avx2<LoadFloat, x, y>; \
  func[make_tuple(x, y, true)] = DegrainN_float_avx2<LoadHalf, x, y>;
  MVTOOLS_BLOCKSIZES(MAKE_FN)
#undef MAKE_FN
  auto it = func.find(make_tuple(blockWidth, blockHeight, half));
  return it != func.end() ? it->second : nullptr;
}

// As Overlaps_float_C (float source) and Overlaps_half_C (half source): dst += src * (win * (1/2048))
template<class L, int blockWidth, int blockHeight>
MV_TARGET_F16C
static void Overlaps_float_avx2(uint16_t *pDst0, int nDstPitch, const unsigned char *pSrc, int nSrcPitch, short *pWin, int nWinPitch)
{
  float *pDst = reinterpret_cast<float *>(pDst0);
  const float scale = 1.0f / 2048.0f;
  for (int j = 0; j < blockHeight; j++)
  {
    int i = 0;
    for (; i + 8 <= blockWidth; i += 8) {
      const __m256 win = _mm256_mul_ps(_mm256_cvtepi32_ps(_mm256_cvtepi16_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i *>(pWin + i)))), _mm256_set1_ps(scale));
      _mm256_storeu_ps(pDst + i, _mm256_add_ps(_mm256_loadu_ps(pDst + i), _mm256_mul_ps(L::load8(pSrc, i), win)));
    }
    if constexpr (blockWidth % 8 >= 4) {
      const __m128 win = _mm_mul_ps(_mm_cvtepi32_ps(_mm_cvtepi16_epi32(_mm_loadl_epi64(reinterpret_cast<const __m128i *>(pWin + i)))), _mm_set1_ps(scale));
      _mm_storeu_ps(pDst + i, _mm_add_ps(_mm_loadu_ps(pDst + i), _mm_mul_ps(L::load4(pSrc, i), win)));
      i += 4;
    }
    for (; i < blockWidth; i++) {
      const float win = pWin[i] * scale;
      pDst[i] = pDst[i] + L::load1(pSrc, i) * win;
    }
    pDst += nDstPitch;
    pSrc += nSrcPitch;
    pWin += nWinPitch;
  }
}

static OverlapsFunction* get_overlaps_avx2(int blockWidth, int blockHeight, bool half)
{
  std::map<std::tuple<int, int, bool>, OverlapsFunction*> func;
  using std::make_tuple;
#define MAKE_FN(x, y) \
  func[make_tuple(x, y, false)] = Overlaps_float_avx2<LoadFloat, x, y>; \
  func[make_tuple(x, y, true)] = Overlaps_float_avx2<LoadHalf, x, y>;
  MVTOOLS_BLOCKSIZES(MAKE_FN)
#undef MAKE_FN
  auto it = func.find(make_tuple(blockWidth, blockHeight, half));
  return it != func.end() ? it->second : nullptr;
}

OverlapsFunction* get_overlaps_float_avx2(int blockWidth, int blockHeight) { return get_overlaps_avx2(blockWidth, blockHeight, false); }
OverlapsFunction* get_overlaps_half_avx2(int blockWidth, int blockHeight) { return get_overlaps_avx2(blockWidth, blockHeight, true); }

// As LimitChanges_float_c / LimitChanges_srchalf_targetfloat_c: dst = clamp(dst, src - limit, src + limit) with
// clamp(n, lo, hi): n = n > hi ? hi : n; n < lo ? lo : n. minps(hi, n) is (hi < n ? hi : n): the same for NaN and
// for equal values (-0 / +0) as the ternary, maxps(lo, n) likewise.
template<class L>
MV_TARGET_F16C
static void LimitChanges_float_avx2(unsigned char *pDst, int nDstPitch, const unsigned char *pSrc, int nSrcPitch, const int nWidth, int nHeight, float nLimit_f)
{
  const __m256 lim8 = _mm256_set1_ps(nLimit_f);
  const __m128 lim4 = _mm_set1_ps(nLimit_f);
  for (int h = 0; h < nHeight; h++)
  {
    float *dst = reinterpret_cast<float *>(pDst);
    int i = 0;
    for (; i + 8 <= nWidth; i += 8) {
      const __m256 s = L::load8(pSrc, i);
      const __m256 n = _mm256_min_ps(_mm256_add_ps(s, lim8), _mm256_loadu_ps(dst + i));
      _mm256_storeu_ps(dst + i, _mm256_max_ps(_mm256_sub_ps(s, lim8), n));
    }
    if (i + 4 <= nWidth) {
      const __m128 s = L::load4(pSrc, i);
      const __m128 n = _mm_min_ps(_mm_add_ps(s, lim4), _mm_loadu_ps(dst + i));
      _mm_storeu_ps(dst + i, _mm_max_ps(_mm_sub_ps(s, lim4), n));
      i += 4;
    }
    for (; i < nWidth; i++) {
      const float s = L::load1(pSrc, i);
      const float lo = s - nLimit_f, hi = s + nLimit_f;
      float n = dst[i];
      n = n > hi ? hi : n;
      dst[i] = n < lo ? lo : n;
    }
    pDst += nDstPitch;
    pSrc += nSrcPitch;
  }
}

LimitFunction_t* get_limit_float_avx2(bool half)
{
  return half ? LimitChanges_float_avx2<LoadHalf> : LimitChanges_float_avx2<LoadFloat>;
}
