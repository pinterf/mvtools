// aarch64 NEON flow kernels: FlowInter, FlowInterExtra, FlowInterSimple (MFlowFps, MFlowInter) and the MFlow fetch;
// see MaskFun.hpp / MVFlow.cpp for the C and MaskFun_avx2.cpp for the x86 version.
// MFlowBlur has no NEON kernel: one was measured in 2.7.50 (the divisions in float lanes, the samples per lane):
// no gain on a Cortex-A76 (RPi 5), the C kernel waits for its sample loads (NEON has no gather).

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

// 8 and 16 bit pixels, 8 pixels per step (two 32 bit lane quads); the same results as the C kernels:
// - the vector scaling (v * t) >> 8, the addresses vy * pitch + vx + (x << pel) as in C;
// - the fetch: where the 8 addresses are consecutive in the pel step (a block area with one vector) one load,
//   de-interleaving for pel 2 and 4 (vld2 / vld4: every 2nd / 4th pixel; reads up to 3 pixels past the last
//   wanted one, as the AVX2 32 byte load: the reference planes are Avisynth frames, super / finest clip, with
//   padding), else 8 single lane loads (NEON has no gather);
// - the blend in float, the operations of the C in the same order (see MaskFun.hpp), no fused multiply-add,
//   rounded half up.
// The row tail (width % 8) is done by the C kernel on the remaining columns.

// The float operations must be the same as in the C: separate multiply and add. The file is compiled with
// -ffp-contract=off (CMake): GCC contracts the intrinsics as well (vmulq_f32 is a * b for it), Clang with
// -ffp-contract=fast too, ignoring "#pragma clang fp contract(off)". Also for the C kernels included below (the
// row tails). MSVC ARM64 does not contract.

#include "MaskFun.h" // includes MaskFun.hpp (the C kernels, used for the row tails)
#include "def.h"
#include <arm_neon.h>

namespace {

// 8 int32 values: lanes 0-3, 4-7
struct I8 {
  int32x4_t lo, hi;
};

// the per-kernel constants: the lane positions (x << pel) and the pitch
struct FlowConst {
  int32x4_t laneLo, laneHi; // (0..3) << pel, (4..7) << pel
  int32x4_t pitch;
};

static MV_FORCEINLINE FlowConst MakeFlowConst(int nPelLog2, int rpitch)
{
  static const int32_t lanes[8] = { 0, 1, 2, 3, 4, 5, 6, 7 };
  const int32x4_t sh = vdupq_n_s32(nPelLog2);
  FlowConst c;
  c.laneLo = vshlq_s32(vld1q_s32(lanes), sh);
  c.laneHi = vshlq_s32(vld1q_s32(lanes + 4), sh);
  c.pitch = vdupq_n_s32(rpitch);
  return c;
}

// the pixel positions of the 8 lanes in the row: (w + i) << pel
static MV_FORCEINLINE I8 LanePos(const FlowConst &c, int wpos)
{
  const int32x4_t b = vdupq_n_s32(wpos);
  I8 r;
  r.lo = vaddq_s32(b, c.laneLo);
  r.hi = vaddq_s32(b, c.laneHi);
  return r;
}

// the vector component scaled to the intermediate time: (v * t) >> 8 (arithmetic shift, as the C)
static MV_FORCEINLINE I8 ScaleVec(const short *v, int32x4_t t)
{
  const int16x8_t v16 = vld1q_s16(v);
  I8 r;
  r.lo = vshrq_n_s32(vmulq_s32(vmovl_s16(vget_low_s16(v16)), t), 8);
  r.hi = vshrq_n_s32(vmulq_s32(vmovl_s16(vget_high_s16(v16)), t), 8);
  return r;
}

// vy * pitch + vx + pos
static MV_FORCEINLINE I8 Address(const I8 &vx, const I8 &vy, const I8 &pos, int32x4_t pitch)
{
  I8 r;
  r.lo = vmlaq_s32(vaddq_s32(vx.lo, pos.lo), vy.lo, pitch);
  r.hi = vmlaq_s32(vaddq_s32(vx.hi, pos.hi), vy.hi, pitch);
  return r;
}

// 8 pixels at the addresses adr (pixel units), as 16 bit lanes. Consecutive in the pel step
// (adr[i] == adr[0] + (i << pel)): one (de-interleaving) load, else 8 lane loads.
template<typename pixel_t, int NPELL2>
static MV_FORCEINLINE uint16x8_t Fetch(const pixel_t *p, const I8 &adr, const FlowConst &c)
{
  const int a0 = vgetq_lane_s32(adr.lo, 0);
  const int32x4_t b = vdupq_n_s32(a0);
  const uint32x4_t eq = vandq_u32(vceqq_s32(adr.lo, vaddq_s32(b, c.laneLo)), vceqq_s32(adr.hi, vaddq_s32(b, c.laneHi)));
  const bool consecutive = vminvq_u32(eq) == 0xFFFFFFFFu;
  if constexpr (sizeof(pixel_t) == 1) {
    const uint8_t *q = reinterpret_cast<const uint8_t *>(p);
    uint8x8_t v;
    if (consecutive) {
      if constexpr (NPELL2 == 0)
        v = vld1_u8(q + a0);
      else if constexpr (NPELL2 == 1)
        v = vld2_u8(q + a0).val[0]; // bytes 0, 2, .., 14
      else
        v = vld4_u8(q + a0).val[0]; // bytes 0, 4, .., 28
    }
    else {
      // 8 independent scalar loads combined in a general register, one move to the vector register (lane loads
      // into one vector would be a serial chain: each depends on the previous one)
      int32_t a[8];
      vst1q_s32(a, adr.lo);
      vst1q_s32(a + 4, adr.hi);
      const uint64_t b =
        (uint64_t)q[a[0]] | ((uint64_t)q[a[1]] << 8) | ((uint64_t)q[a[2]] << 16) | ((uint64_t)q[a[3]] << 24) |
        ((uint64_t)q[a[4]] << 32) | ((uint64_t)q[a[5]] << 40) | ((uint64_t)q[a[6]] << 48) | ((uint64_t)q[a[7]] << 56);
      v = vcreate_u8(b);
    }
    return vmovl_u8(v);
  }
  else {
    const uint16_t *q = reinterpret_cast<const uint16_t *>(p);
    if (consecutive) {
      if constexpr (NPELL2 == 0)
        return vld1q_u16(q + a0);
      else if constexpr (NPELL2 == 1)
        return vld2q_u16(q + a0).val[0]; // words 0, 2, .., 14
      else
        return vld4q_u16(q + a0).val[0]; // words 0, 4, .., 28
    }
    // independent scalar loads, see above
    int32_t a[8];
    vst1q_s32(a, adr.lo);
    vst1q_s32(a + 4, adr.hi);
    const uint64_t lo = (uint64_t)q[a[0]] | ((uint64_t)q[a[1]] << 16) | ((uint64_t)q[a[2]] << 32) | ((uint64_t)q[a[3]] << 48);
    const uint64_t hi = (uint64_t)q[a[4]] | ((uint64_t)q[a[5]] << 16) | ((uint64_t)q[a[6]] << 32) | ((uint64_t)q[a[7]] << 48);
    return vcombine_u16(vcreate_u16(lo), vcreate_u16(hi));
  }
}

// 8 values as float: lanes 0-3, 4-7
struct F8 {
  float32x4_t lo, hi;
};

static MV_FORCEINLINE F8 ToF8(uint16x8_t v)
{
  F8 r;
  r.lo = vcvtq_f32_u32(vmovl_u16(vget_low_u16(v)));
  r.hi = vcvtq_f32_u32(vmovl_u16(vget_high_u16(v)));
  return r;
}

// the mask 0..255 as m / 255 (the C: m * (1.0f / 255.0f))
static MV_FORCEINLINE F8 LoadMask(const uint8_t *m)
{
  F8 r = ToF8(vmovl_u8(vld1_u8(m)));
  const float32x4_t s = vdupq_n_f32(1.0f / 255.0f);
  r.lo = vmulq_f32(r.lo, s);
  r.hi = vmulq_f32(r.hi, s);
  return r;
}

// the results rounded half up, (int)(v + 0.5f), stored as 8 pixels (in range: convex blends of pixels)
template<typename pixel_t>
static MV_FORCEINLINE void StoreRounded(pixel_t *dst, float32x4_t lo, float32x4_t hi)
{
  const float32x4_t half = vdupq_n_f32(0.5f);
  const uint16x8_t q = vcombine_u16(vqmovun_s32(vcvtq_s32_f32(vaddq_f32(lo, half))), vqmovun_s32(vcvtq_s32_f32(vaddq_f32(hi, half))));
  if constexpr (sizeof(pixel_t) == 1)
    vst1_u8(reinterpret_cast<uint8_t *>(dst), vqmovn_u16(q));
  else
    vst1q_u16(reinterpret_cast<uint16_t *>(dst), q);
}

template<typename pixel_t>
static MV_FORCEINLINE void StorePixels(pixel_t *dst, uint16x8_t q)
{
  if constexpr (sizeof(pixel_t) == 1)
    vst1_u8(reinterpret_cast<uint8_t *>(dst), vmovn_u16(q));
  else
    vst1q_u16(reinterpret_cast<uint16_t *>(dst), q);
}

} // namespace

// the common setup of a kernel: pixel pitches, the lane positions, the times
#define FLOW_NEON_SETUP \
  const int dpitch = dst_pitch / (int)sizeof(pixel_t); \
  const int rpitch = ref_pitch / (int)sizeof(pixel_t); \
  pixel_t *pdst = reinterpret_cast<pixel_t *>(pdst8); \
  const pixel_t *prefB = reinterpret_cast<const pixel_t *>(prefB8); \
  const pixel_t *prefF = reinterpret_cast<const pixel_t *>(prefF8); \
  const FlowConst fc = MakeFlowConst(NPELL2, rpitch); \
  const int32x4_t tF = vdupq_n_s32(time256); \
  const int32x4_t tB = vdupq_n_s32(256 - time256); \
\
  const float time256_f = time256 / 256.0f; /* as the C */ \
  const float32x4_t tf = vdupq_n_f32(time256_f); \
  const float32x4_t itf = vdupq_n_f32(1.0f - time256_f); \
  const float32x4_t one = vdupq_n_f32(1.0f); \
  const int width8 = width & ~7;

// the C kernel on the columns width8.. (the pointers moved to that column)
#define FLOW_NEON_TAIL(cfunc, ...) \
  if (width8 < width) \
    cfunc<pixel_t, NPELL2>(pdst8 + width8 * sizeof(pixel_t), dst_pitch, \
      prefB8 + (width8 << NPELL2) * sizeof(pixel_t), prefF8 + (width8 << NPELL2) * sizeof(pixel_t), ref_pitch, \
      VXFullB + width8, VXFullF + width8, VYFullB + width8, VYFullF + width8, MaskB + width8, MaskF + width8, \
      VPitch, width - width8, height, time256 __VA_ARGS__);

template<typename pixel_t, int NPELL2>
void FlowInterSimple_neon(
  uint8_t *pdst8, int dst_pitch, const uint8_t *prefB8, const uint8_t *prefF8, int ref_pitch,
  short *VXFullB, short *VXFullF, short *VYFullB, short *VYFullF, uint8_t *MaskB, uint8_t *MaskF,
  int VPitch, int width, int height, int time256)
{
  FLOW_NEON_SETUP
  const uint8_t *mB = MaskB, *mFp = MaskF;
  const short *vxB = VXFullB, *vyB = VYFullB, *vxF = VXFullF, *vyF = VYFullF;
  for (int h = 0; h < height; h++)
  {
    for (int w = 0; w < width8; w += 8) {
      const I8 pos = LanePos(fc, w << NPELL2);
      const F8 fF = ToF8(Fetch<pixel_t, NPELL2>(prefF, Address(ScaleVec(vxF + w, tF), ScaleVec(vyF + w, tF), pos, fc.pitch), fc));
      const F8 fB = ToF8(Fetch<pixel_t, NPELL2>(prefB, Address(ScaleVec(vxB + w, tB), ScaleVec(vyB + w, tB), pos, fc.pitch), fc));
      const F8 mFf = LoadMask(mFp + w);
      const F8 mBf = LoadMask(mB + w);
      if (time256 == 128) {
        // ((F + B) + (B - F) * (mF - mB)) * 0.5
        const float32x4_t h5 = vdupq_n_f32(0.5f);
        const float32x4_t lo = vmulq_f32(vaddq_f32(vaddq_f32(fF.lo, fB.lo), vmulq_f32(vsubq_f32(fB.lo, fF.lo), vsubq_f32(mFf.lo, mBf.lo))), h5);
        const float32x4_t hi = vmulq_f32(vaddq_f32(vaddq_f32(fF.hi, fB.hi), vmulq_f32(vsubq_f32(fB.hi, fF.hi), vsubq_f32(mFf.hi, mBf.hi))), h5);
        StoreRounded(pdst + w, lo, hi);
      }
      else {
        // p1 = F * (1 - mF) + B * mF, p2 = B * (1 - mB) + F * mB, p1 * (1 - t) + p2 * t
        const float32x4_t p1lo = vaddq_f32(vmulq_f32(fF.lo, vsubq_f32(one, mFf.lo)), vmulq_f32(fB.lo, mFf.lo));
        const float32x4_t p1hi = vaddq_f32(vmulq_f32(fF.hi, vsubq_f32(one, mFf.hi)), vmulq_f32(fB.hi, mFf.hi));
        const float32x4_t p2lo = vaddq_f32(vmulq_f32(fB.lo, vsubq_f32(one, mBf.lo)), vmulq_f32(fF.lo, mBf.lo));
        const float32x4_t p2hi = vaddq_f32(vmulq_f32(fB.hi, vsubq_f32(one, mBf.hi)), vmulq_f32(fF.hi, mBf.hi));
        StoreRounded(pdst + w, vaddq_f32(vmulq_f32(p1lo, itf), vmulq_f32(p2lo, tf)), vaddq_f32(vmulq_f32(p1hi, itf), vmulq_f32(p2hi, tf)));
      }
    }
    pdst += dpitch;
    prefB += rpitch << NPELL2;
    prefF += rpitch << NPELL2;
    vxB += VPitch; vyB += VPitch; vxF += VPitch; vyF += VPitch;
    mB += VPitch; mFp += VPitch;
  }
  FLOW_NEON_TAIL(FlowInterSimple_NPel, )
}

template<typename pixel_t, int NPELL2>
void FlowInter_neon(
  uint8_t *pdst8, int dst_pitch, const uint8_t *prefB8, const uint8_t *prefF8, int ref_pitch,
  short *VXFullB, short *VXFullF, short *VYFullB, short *VYFullF, uint8_t *MaskB, uint8_t *MaskF,
  int VPitch, int width, int height, int time256)
{
  FLOW_NEON_SETUP
  const uint8_t *mB = MaskB, *mFp = MaskF;
  const short *vxB = VXFullB, *vyB = VYFullB, *vxF = VXFullF, *vyF = VYFullF;
  for (int h = 0; h < height; h++)
  {
    for (int w = 0; w < width8; w += 8) {
      const I8 pos = LanePos(fc, w << NPELL2);
      const F8 fF = ToF8(Fetch<pixel_t, NPELL2>(prefF, Address(ScaleVec(vxF + w, tF), ScaleVec(vyF + w, tF), pos, fc.pitch), fc));
      const F8 fB = ToF8(Fetch<pixel_t, NPELL2>(prefB, Address(ScaleVec(vxB + w, tB), ScaleVec(vyB + w, tB), pos, fc.pitch), fc));
      const F8 F0 = ToF8(Fetch<pixel_t, NPELL2>(prefF, pos, fc)); // zero vector
      const F8 B0 = ToF8(Fetch<pixel_t, NPELL2>(prefB, pos, fc));
      const F8 mFf = LoadMask(mFp + w);
      const F8 mBf = LoadMask(mB + w);
      float32x4_t out[2];
      for (int k = 0; k < 2; k++) {
        const float32x4_t F = k ? fF.hi : fF.lo, B = k ? fB.hi : fB.lo;
        const float32x4_t mF = k ? mFf.hi : mFf.lo, mBv = k ? mBf.hi : mBf.lo;
        const float32x4_t a = vsubq_f32(one, mF), c = vsubq_f32(one, mBv);
        const float32x4_t x1 = vaddq_f32(vmulq_f32(B, c), vmulq_f32(mBv, k ? F0.hi : F0.lo));
        const float32x4_t x2 = vaddq_f32(vmulq_f32(F, a), vmulq_f32(mF, k ? B0.hi : B0.lo));
        const float32x4_t sF = vaddq_f32(vmulq_f32(F, a), vmulq_f32(mF, x1));
        const float32x4_t sB = vaddq_f32(vmulq_f32(B, c), vmulq_f32(mBv, x2));
        out[k] = vaddq_f32(vmulq_f32(sF, itf), vmulq_f32(sB, tf));
      }
      StoreRounded(pdst + w, out[0], out[1]);
    }
    pdst += dpitch;
    prefB += rpitch << NPELL2;
    prefF += rpitch << NPELL2;
    vxB += VPitch; vyB += VPitch; vxF += VPitch; vyF += VPitch;
    mB += VPitch; mFp += VPitch;
  }
  FLOW_NEON_TAIL(FlowInter_NPel, )
}

template<typename pixel_t, int NPELL2>
void FlowInterExtra_neon(
  uint8_t *pdst8, int dst_pitch, const uint8_t *prefB8, const uint8_t *prefF8, int ref_pitch,
  short *VXFullB, short *VXFullF, short *VYFullB, short *VYFullF, uint8_t *MaskB, uint8_t *MaskF,
  int VPitch, int width, int height, int time256,
  short *VXFullBB, short *VXFullFF, short *VYFullBB, short *VYFullFF)
{
  FLOW_NEON_SETUP
  const uint8_t *mB = MaskB, *mFp = MaskF;
  const short *vxB = VXFullB, *vyB = VYFullB, *vxF = VXFullF, *vyF = VYFullF;
  const short *vxBB = VXFullBB, *vyBB = VYFullBB, *vxFF = VXFullFF, *vyFF = VYFullFF;
  for (int h = 0; h < height; h++)
  {
    for (int w = 0; w < width8; w += 8) {
      const I8 pos = LanePos(fc, w << NPELL2);
      const uint16x8_t F = Fetch<pixel_t, NPELL2>(prefF, Address(ScaleVec(vxF + w, tF), ScaleVec(vyF + w, tF), pos, fc.pitch), fc);
      const uint16x8_t FF = Fetch<pixel_t, NPELL2>(prefF, Address(ScaleVec(vxFF + w, tF), ScaleVec(vyFF + w, tF), pos, fc.pitch), fc);
      const uint16x8_t B = Fetch<pixel_t, NPELL2>(prefB, Address(ScaleVec(vxB + w, tB), ScaleVec(vyB + w, tB), pos, fc.pitch), fc);
      const uint16x8_t BB = Fetch<pixel_t, NPELL2>(prefB, Address(ScaleVec(vxBB + w, tB), ScaleVec(vyBB + w, tB), pos, fc.pitch), fc);
      const uint16x8_t minfb = vminq_u16(F, B);
      const uint16x8_t maxfb = vmaxq_u16(F, B);
      // Median3r(minfb, x, maxfb) with minfb <= maxfb: x clamped to [minfb, maxfb]
      const F8 medBB = ToF8(vminq_u16(vmaxq_u16(BB, minfb), maxfb));
      const F8 medFF = ToF8(vminq_u16(vmaxq_u16(FF, minfb), maxfb));
      const F8 fF = ToF8(F), fB = ToF8(B);
      const F8 mFf = LoadMask(mFp + w);
      const F8 mBf = LoadMask(mB + w);
      // sF = med(BB) * mF + F * (1 - mF), sB = med(FF) * mB + B * (1 - mB), sF * (1 - t) + sB * t
      const float32x4_t sFlo = vaddq_f32(vmulq_f32(medBB.lo, mFf.lo), vmulq_f32(fF.lo, vsubq_f32(one, mFf.lo)));
      const float32x4_t sFhi = vaddq_f32(vmulq_f32(medBB.hi, mFf.hi), vmulq_f32(fF.hi, vsubq_f32(one, mFf.hi)));
      const float32x4_t sBlo = vaddq_f32(vmulq_f32(medFF.lo, mBf.lo), vmulq_f32(fB.lo, vsubq_f32(one, mBf.lo)));
      const float32x4_t sBhi = vaddq_f32(vmulq_f32(medFF.hi, mBf.hi), vmulq_f32(fB.hi, vsubq_f32(one, mBf.hi)));
      StoreRounded(pdst + w, vaddq_f32(vmulq_f32(sFlo, itf), vmulq_f32(sBlo, tf)), vaddq_f32(vmulq_f32(sFhi, itf), vmulq_f32(sBhi, tf)));
    }
    pdst += dpitch;
    prefB += rpitch << NPELL2;
    prefF += rpitch << NPELL2;
    vxB += VPitch; vyB += VPitch; vxF += VPitch; vyF += VPitch;
    vxBB += VPitch; vyBB += VPitch; vxFF += VPitch; vyFF += VPitch;
    mB += VPitch; mFp += VPitch;
  }
  FLOW_NEON_TAIL(FlowInterExtra_NPel, , VXFullBB + width8, VXFullFF + width8, VYFullBB + width8, VYFullFF + width8)
}

#define FLOW_NEON_INSTANTIATE(pixel_t, NPELL2) \
template void FlowInterSimple_neon<pixel_t, NPELL2>(uint8_t *, int, const uint8_t *, const uint8_t *, int, \
  short *, short *, short *, short *, uint8_t *, uint8_t *, int, int, int, int); \
template void FlowInter_neon<pixel_t, NPELL2>(uint8_t *, int, const uint8_t *, const uint8_t *, int, \
  short *, short *, short *, short *, uint8_t *, uint8_t *, int, int, int, int); \
template void FlowInterExtra_neon<pixel_t, NPELL2>(uint8_t *, int, const uint8_t *, const uint8_t *, int, \
  short *, short *, short *, short *, uint8_t *, uint8_t *, int, int, int, int, short *, short *, short *, short *);

FLOW_NEON_INSTANTIATE(uint8_t, 0)
FLOW_NEON_INSTANTIATE(uint8_t, 1)
FLOW_NEON_INSTANTIATE(uint8_t, 2)
FLOW_NEON_INSTANTIATE(uint16_t, 0)
FLOW_NEON_INSTANTIATE(uint16_t, 1)
FLOW_NEON_INSTANTIATE(uint16_t, 2)

// MFlow fetch mode (see MVFlow::Fetch_NPel): pdst[x] = pref[vy * pitch + vx + (x << pel)],
// vx = (VX * t + 128) >> 8 (arithmetic shift, as the C). The row tail (width % 8) in C.
template<typename pixel_t, int NPELL2>
void FlowFetch_neon(uint8_t *pdst8, int dst_pitch, const uint8_t *pref8, int ref_pitch,
  const short *VXFull, int VXPitch, const short *VYFull, int VYPitch, int width, int height, int time256)
{
  const int dpitch = dst_pitch / (int)sizeof(pixel_t);
  const int rpitch = ref_pitch / (int)sizeof(pixel_t);
  pixel_t *pdst = reinterpret_cast<pixel_t *>(pdst8);
  const pixel_t *pref = reinterpret_cast<const pixel_t *>(pref8);
  const FlowConst fc = MakeFlowConst(NPELL2, rpitch);
  const int32x4_t tv = vdupq_n_s32(time256);
  const int32x4_t rnd = vdupq_n_s32(128);
  const int widthN = width & ~7;
  for (int h = 0; h < height; h++) {
    for (int w = 0; w < widthN; w += 8) {
      const int16x8_t vx16 = vld1q_s16(VXFull + w);
      const int16x8_t vy16 = vld1q_s16(VYFull + w);
      I8 vx, vy;
      vx.lo = vshrq_n_s32(vmlaq_s32(rnd, vmovl_s16(vget_low_s16(vx16)), tv), 8);
      vx.hi = vshrq_n_s32(vmlaq_s32(rnd, vmovl_s16(vget_high_s16(vx16)), tv), 8);
      vy.lo = vshrq_n_s32(vmlaq_s32(rnd, vmovl_s16(vget_low_s16(vy16)), tv), 8);
      vy.hi = vshrq_n_s32(vmlaq_s32(rnd, vmovl_s16(vget_high_s16(vy16)), tv), 8);
      StorePixels(pdst + w, Fetch<pixel_t, NPELL2>(pref, Address(vx, vy, LanePos(fc, w << NPELL2), fc.pitch), fc));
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

#define FLOW_FETCH_INSTANTIATE(pixel_t, NPELL2) template void FlowFetch_neon<pixel_t, NPELL2>(uint8_t *, int, const uint8_t *, int, const short *, int, const short *, int, int, int, int);
FLOW_FETCH_INSTANTIATE(uint8_t, 0)
FLOW_FETCH_INSTANTIATE(uint8_t, 1)
FLOW_FETCH_INSTANTIATE(uint8_t, 2)
FLOW_FETCH_INSTANTIATE(uint16_t, 0)
FLOW_FETCH_INSTANTIATE(uint16_t, 1)
FLOW_FETCH_INSTANTIATE(uint16_t, 2)
