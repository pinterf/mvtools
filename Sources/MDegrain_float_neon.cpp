// MDegrain1-6 (float, half), MDegrainN (half): NEON kernels (MDegrain_float.h). Fused as GCC contracts the C
// kernels on AArch64: refF * WRefF + refB * WRefB -> fma(refF, WRefF, refB * WRefB), the sum then added (as
// DegrainN_float_neon in MDegrainN_neon.cpp). Half: widened in the register (fcvtl, exact).
// 4 samples per step, the rest by the C expression (contracted the same way by the compiler).

// This program is free software; you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation; either version 2 of the License, or
// (at your option) any later version.

#include "MDegrain_float.h"
#include "BlockSizes.h"
#include "float16.h"
#include <arm_neon.h>
#include <map>
#include <tuple>

struct LoadFloatN {
  static MV_FORCEINLINE float32x4_t load4(const BYTE *p, int x) { return vld1q_f32(reinterpret_cast<const float *>(p) + x); }
  static MV_FORCEINLINE float load1(const BYTE *p, int x) { return reinterpret_cast<const float *>(p)[x]; }
};
struct LoadHalfN {
  static MV_FORCEINLINE float32x4_t load4(const BYTE *p, int x) {
    return vcvt_f32_f16(vreinterpret_f16_u16(vld1_u16(reinterpret_cast<const uint16_t *>(p) + x)));
  }
  static MV_FORCEINLINE float load1(const BYTE *p, int x) { return half_to_float(reinterpret_cast<const uint16_t *>(p)[x]); }
};

template<class L, int level>
static void Degrain1to6_float_neon(BYTE *pDst, int WidthHeightForC, int nDstPitch, const BYTE *pSrc, int nSrcPitch,
  const BYTE *pRefB[MAX_DEGRAIN], int BPitch[MAX_DEGRAIN], const BYTE *pRefF[MAX_DEGRAIN], int FPitch[MAX_DEGRAIN],
  int WSrc, int WRefB[MAX_DEGRAIN], int WRefF[MAX_DEGRAIN])
{
  const int blockWidth = (WidthHeightForC >> 16);
  const int blockHeight = (WidthHeightForC & 0xFFFF);
  const float scaleback = 1.0f / (1 << DEGRAIN_WEIGHT_BITS);
  for (int h = 0; h < blockHeight; h++)
  {
    float *dst = reinterpret_cast<float *>(pDst);
    int x = 0;
    for (; x + 4 <= blockWidth; x += 4) {
      float32x4_t val = vmulq_f32(L::load4(pSrc, x), vdupq_n_f32((float)WSrc));
      for (int k = 0; k < level; k++) {
        const float32x4_t t = vfmaq_f32(vmulq_f32(L::load4(pRefB[k], x), vdupq_n_f32((float)WRefB[k])),
          L::load4(pRefF[k], x), vdupq_n_f32((float)WRefF[k]));
        val = vaddq_f32(val, t);
      }
      vst1q_f32(dst + x, vmulq_f32(val, vdupq_n_f32(scaleback)));
    }
    for (; x < blockWidth; x++) {
      float val = L::load1(pSrc, x) * WSrc;
      for (int k = 0; k < level; k++)
        val += L::load1(pRefF[k], x) * WRefF[k] + L::load1(pRefB[k], x) * WRefB[k];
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

Denoise1to6Function* get_degrain1to6_float_neon(int level, bool half)
{
  switch (level) {
  case 1: return half ? Degrain1to6_float_neon<LoadHalfN, 1> : Degrain1to6_float_neon<LoadFloatN, 1>;
  case 2: return half ? Degrain1to6_float_neon<LoadHalfN, 2> : Degrain1to6_float_neon<LoadFloatN, 2>;
  case 3: return half ? Degrain1to6_float_neon<LoadHalfN, 3> : Degrain1to6_float_neon<LoadFloatN, 3>;
  case 4: return half ? Degrain1to6_float_neon<LoadHalfN, 4> : Degrain1to6_float_neon<LoadFloatN, 4>;
  case 5: return half ? Degrain1to6_float_neon<LoadHalfN, 5> : Degrain1to6_float_neon<LoadFloatN, 5>;
  case 6: return half ? Degrain1to6_float_neon<LoadHalfN, 6> : Degrain1to6_float_neon<LoadFloatN, 6>;
  default: return nullptr;
  }
}

// As DegrainN_float_neon (MDegrainN_neon.cpp), the source half
template<int blockWidth, int blockHeight>
static void DegrainN_half_neon(BYTE *pDst, int nDstPitch, const BYTE *pSrc, int nSrcPitch,
  const BYTE *pRef[], int Pitch[], int Wall[], int trad)
{
  constexpr int w4 = blockWidth / 4 * 4;
  const float scaleback = 1.0f / (1 << DEGRAIN_WEIGHT_BITS);
  const float32x4_t vscale = vdupq_n_f32(scaleback);
  const float32x4_t vzero = vdupq_n_f32(0.0f);
  for (int h = 0; h < blockHeight; ++h)
  {
    float *dst = reinterpret_cast<float *>(pDst);
    for (int x = 0; x < w4; x += 4) {
      float32x4_t val = vfmaq_f32(vzero, LoadHalfN::load4(pSrc, x), vdupq_n_f32((float)Wall[0]));
      for (int k = 0; k < trad; ++k) {
        const float32x4_t a = LoadHalfN::load4(pRef[k * 2], x);
        const float32x4_t b = LoadHalfN::load4(pRef[k * 2 + 1], x);
        const float32x4_t t = vfmaq_f32(vmulq_f32(b, vdupq_n_f32((float)Wall[k * 2 + 2])), a, vdupq_n_f32((float)Wall[k * 2 + 1]));
        val = vaddq_f32(val, t);
      }
      vst1q_f32(dst + x, vmulq_f32(val, vscale));
    }
    for (int x = w4; x < blockWidth; ++x) {
      float val = LoadHalfN::load1(pSrc, x) * (float)Wall[0] + 0.0f;
      for (int k = 0; k < trad; ++k)
        val += LoadHalfN::load1(pRef[k * 2], x) * (float)Wall[k * 2 + 1] + LoadHalfN::load1(pRef[k * 2 + 1], x) * (float)Wall[k * 2 + 2];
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

DegrainNFloatFunction* get_degrainN_half_neon(int blockWidth, int blockHeight)
{
  std::map<std::tuple<int, int>, DegrainNFloatFunction*> func;
  using std::make_tuple;
#define MAKE_FN(x, y) func[make_tuple(x, y)] = DegrainN_half_neon<x, y>;
  MVTOOLS_BLOCKSIZES(MAKE_FN)
#undef MAKE_FN
  auto it = func.find(make_tuple(blockWidth, blockHeight));
  return it != func.end() ? it->second : nullptr;
}

// As Overlaps_float_neon (overlap_neon.cpp), the source half: dst = fma(dst, src, win), as GCC contracts the C
template<int blockWidth, int blockHeight>
static void Overlaps_half_neon(uint16_t *pDst0, int nDstPitch, const unsigned char *pSrc, int nSrcPitch, short *pWin, int nWinPitch)
{
  constexpr int w4 = blockWidth / 4 * 4;
  float *pDst = reinterpret_cast<float *>(pDst0);
  const float32x4_t scale = vdupq_n_f32(1.0f / 2048.0f);
  for (int j = 0; j < blockHeight; j++) {
    for (int i = 0; i < w4; i += 4) {
      const float32x4_t win = vmulq_f32(vcvtq_f32_s32(vmovl_s16(vld1_s16(pWin + i))), scale);
      vst1q_f32(pDst + i, vfmaq_f32(vld1q_f32(pDst + i), LoadHalfN::load4(pSrc, i), win));
    }
    for (int i = w4; i < blockWidth; i++) {
      const float win = pWin[i] * (1.0f / 2048.0f);
      pDst[i] = pDst[i] + LoadHalfN::load1(pSrc, i) * win;
    }
    pDst += nDstPitch;
    pSrc += nSrcPitch;
    pWin += nWinPitch;
  }
}

OverlapsFunction* get_overlaps_half_neon(int blockWidth, int blockHeight)
{
  std::map<std::tuple<int, int>, OverlapsFunction*> func;
  using std::make_tuple;
#define MAKE_FN(x, y) func[make_tuple(x, y)] = Overlaps_half_neon<x, y>;
  MVTOOLS_BLOCKSIZES(MAKE_FN)
#undef MAKE_FN
  auto it = func.find(make_tuple(blockWidth, blockHeight));
  return it != func.end() ? it->second : nullptr;
}

// As LimitChanges_float_c / LimitChanges_srchalf_targetfloat_c: clamp(n, lo, hi) = (n > hi ? hi : n), then
// (n < lo ? lo : n), by compare and select (vminq / vminnmq would differ for NaN)
template<class L>
static void LimitChanges_float_neon(unsigned char *pDst, int nDstPitch, const unsigned char *pSrc, int nSrcPitch, const int nWidth, int nHeight, float nLimit_f)
{
  const float32x4_t lim = vdupq_n_f32(nLimit_f);
  for (int h = 0; h < nHeight; h++)
  {
    float *dst = reinterpret_cast<float *>(pDst);
    int i = 0;
    for (; i + 4 <= nWidth; i += 4) {
      const float32x4_t s = L::load4(pSrc, i);
      const float32x4_t hi = vaddq_f32(s, lim);
      const float32x4_t lo = vsubq_f32(s, lim);
      float32x4_t n = vld1q_f32(dst + i);
      n = vbslq_f32(vcgtq_f32(n, hi), hi, n);
      n = vbslq_f32(vcltq_f32(n, lo), lo, n);
      vst1q_f32(dst + i, n);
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

LimitFunction_t* get_limit_float_neon(bool half)
{
  return half ? LimitChanges_float_neon<LoadHalfN> : LimitChanges_float_neon<LoadFloatN>;
}
