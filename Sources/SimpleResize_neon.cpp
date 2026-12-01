// SimpleResize: aarch64 NEON horizontal and vertical passes (see SimpleResize.cpp)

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

// The same results as the C code as GCC (and Clang with -ffp-contract=fast) compiles it for aarch64: there the C
// a + (b - a) * w is contracted to a fused multiply-add, here it is vfmaq_f32(a, b - a, w).
// (MSVC ARM64 does not contract the C: 1 ULP differences of the unrounded values are possible there, the rounded
// results differ only when such a value is at a rounding boundary.)

#include "SimpleResize.h"
#include "def.h"
#include <arm_neon.h>

// 4 x BlendRound (SimpleResize.cpp): masks half up, vectors half away from zero, truncation toward zero after +-0.5
template<bool awayFromZero>
static MV_FORCEINLINE int32x4_t BlendRound_neon(const float *r1, const float *r2, float32x4_t w)
{
  const float32x4_t h1 = vld1q_f32(r1);
  const float32x4_t h2 = vld1q_f32(r2);
  const float32x4_t v = vfmaq_f32(h1, vsubq_f32(h2, h1), w);
  uint32x4_t half = vreinterpretq_u32_f32(vdupq_n_f32(0.5f));
  if constexpr (awayFromZero)
    half = vorrq_u32(half, vandq_u32(vreinterpretq_u32_f32(v), vdupq_n_u32(0x80000000u))); // +-0.5 with the sign of v
  return vcvtq_s32_f32(vaddq_f32(v, vreinterpretq_f32_u32(half))); // vcvtq: truncation toward zero
}

// one output row, 8 outputs per step; ISX: OUT_VECTOR x component (the limits depend on x)
template<SimpleResize::OutKind OUTK, typename dst_t, bool ISX>
static int VRow_neon(dst_t *dstp, const float *r1, const float *r2, float w, int row_size, int y, const SimpleResize::OutParams &p)
{
  constexpr bool awayFromZero = OUTK == SimpleResize::OUT_VECTOR;
  const float32x4_t wv = vdupq_n_f32(w);
  // OUT_VECTOR limits (int16), [-pos, real_size - 1 - pos] in pel units:
  // x component: pos per lane (x << nPelLog2), y component: one pos for the row
  static const int16_t lanes[8] = { 0, 1, 2, 3, 4, 5, 6, 7 };
  int16x8_t pos = vshlq_s16(vld1q_s16(lanes), vdupq_n_s16((int16_t)p.nPelLog2));
  const int16x8_t posStep = vdupq_n_s16((int16_t)(8 << p.nPelLog2));
  const int16x8_t realX = vdupq_n_s16((int16_t)((p.real_width << p.nPelLog2) - 1));
  const int16x8_t minY = vdupq_n_s16((int16_t)-(y << p.nPelLog2));
  const int16x8_t maxY = vdupq_n_s16((int16_t)(((p.real_height - y) << p.nPelLog2) - 1));
  // OUT_U16_MASK
  const float32x4_t mul = vdupq_n_f32(p.mask_mul);
  const float32x4_t half = vdupq_n_f32(0.5f);

  int x = 0;
  for (; x + 8 <= row_size; x += 8) {
    // 8 results as int16 (saturating narrow): masks 0..255, vectors in the short range
    int16x8_t v = vcombine_s16(vqmovn_s32(BlendRound_neon<awayFromZero>(r1 + x, r2 + x, wv)),
      vqmovn_s32(BlendRound_neon<awayFromZero>(r1 + x + 4, r2 + x + 4, wv)));
    if constexpr (OUTK == SimpleResize::OUT_U8) {
      vst1_u8(reinterpret_cast<uint8_t *>(dstp + x), vqmovun_s16(v));
    }
    else if constexpr (OUTK == SimpleResize::OUT_U16_MASK) {
      // StretchMask: (int)(v * mask_mul + 0.5f) in float (exact also if fused, see StretchMask)
      const uint16x8_t u = vreinterpretq_u16_s16(v);
      const uint32x4_t lo = vcvtq_u32_f32(vaddq_f32(vmulq_f32(vcvtq_f32_u32(vmovl_u16(vget_low_u16(u))), mul), half));
      const uint32x4_t hi = vcvtq_u32_f32(vaddq_f32(vmulq_f32(vcvtq_f32_u32(vmovl_u16(vget_high_u16(u))), mul), half));
      vst1q_u16(reinterpret_cast<uint16_t *>(dstp + x), vcombine_u16(vqmovn_u32(lo), vqmovn_u32(hi)));
    }
    else {
      if constexpr (ISX) {
        v = vmaxq_s16(vminq_s16(v, vsubq_s16(realX, pos)), vnegq_s16(pos));
        pos = vaddq_s16(pos, posStep);
      }
      else
        v = vmaxq_s16(vminq_s16(v, maxY), minY);
      vst1q_s16(reinterpret_cast<int16_t *>(dstp + x), v);
    }
  }
  return x;
}

template<SimpleResize::OutKind OUTK, typename dst_t>
int SimpleResize_VRow_neon(dst_t *dstp, const float *r1, const float *r2, float w, int row_size, int y, const SimpleResize::OutParams &p)
{
  if constexpr (OUTK == SimpleResize::OUT_VECTOR) {
    if (p.isXpart)
      return VRow_neon<OUTK, dst_t, true>(dstp, r1, r2, w, row_size, y, p);
  }
  return VRow_neon<OUTK, dst_t, false>(dstp, r1, r2, w, row_size, y, p);
}

template int SimpleResize_VRow_neon<SimpleResize::OUT_U8, uint8_t>(uint8_t *, const float *, const float *, float, int, int, const SimpleResize::OutParams &);
template int SimpleResize_VRow_neon<SimpleResize::OUT_U16_MASK, uint16_t>(uint16_t *, const float *, const float *, float, int, int, const SimpleResize::OutParams &);
template int SimpleResize_VRow_neon<SimpleResize::OUT_VECTOR, short>(short *, const float *, const float *, float, int, int, const SimpleResize::OutParams &);

// 8 outputs per step: they read within src[base .. base + 7] (a 32 byte window in two q registers); per 4 outputs
// a table lookup with 16 precomputed byte indexes picks a, another one b (idx: 32 bytes per 4 outputs)
int SimpleResize_HRow_neon(float *h, const float *src, const int *base, const uint8_t *idx, const float *weight, int width)
{
  int x = 0;
  for (; x + 8 <= width; x += 8) {
    // the window as two consecutive registers (tbl needs a register pair), the 64 index bytes in one load:
    // a0 b0 (outputs 0-3), a1 b1 (outputs 4-7); written out (unrolled): GCC kept a 2-step loop and copied the
    // window into new register pairs for every lookup
    const uint8x16x2_t window = vld1q_u8_x2(reinterpret_cast<const uint8_t *>(src + base[x / 8]));
    const uint8x16x4_t ix = vld1q_u8_x4(idx + x * 8);
    const float32x4_t a0 = vreinterpretq_f32_u8(vqtbl2q_u8(window, ix.val[0]));
    const float32x4_t b0 = vreinterpretq_f32_u8(vqtbl2q_u8(window, ix.val[1]));
    const float32x4_t a1 = vreinterpretq_f32_u8(vqtbl2q_u8(window, ix.val[2]));
    const float32x4_t b1 = vreinterpretq_f32_u8(vqtbl2q_u8(window, ix.val[3]));
    vst1q_f32(h + x, vfmaq_f32(a0, vsubq_f32(b0, a0), vld1q_f32(weight + x)));
    vst1q_f32(h + x + 4, vfmaq_f32(a1, vsubq_f32(b1, a1), vld1q_f32(weight + x + 4)));
  }
  return x;
}
