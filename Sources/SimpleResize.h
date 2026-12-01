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

// Bilinear upsizer of the block grid (vectors, masks) to the frame size.

#ifndef __SIMPLERESIZE__
#define __SIMPLERESIZE__

#include	"types.h"
#include <stdint.h>

// 8 bit mask value (0..255) -> 10-16 bit mask, full scale: 0..255 is stretched to 0..max_pixel_value, rounded.
// The same float formula as AviSynth+ ConvertBits(fulls=true, fulld=true): (int)(v * (max / 255.0f) + 0.5f);
// 16 bit: v * 257 exactly. For every v and 9-16 bits it gives the exactly rounded v * max / 255, also when the
// compiler fuses the multiply-add, so the C and SIMD paths (with or without FMA) are equal.
static inline float StretchMaskMul(int bits_per_pixel)
{
  return (float)((1 << bits_per_pixel) - 1) / 255.0f;
}

static inline int StretchMask(int v, float mul)
{
  return (int)(v * mul + 0.5f);
}


class SimpleResize
{
public:
  // the kinds of output; the input is uint8_t (masks) or short (vectors)
  enum OutKind {
    OUT_U8,       // 8 bit mask -> 8 bit mask
    OUT_U16_MASK, // 8 bit mask -> 10-16 bit mask, full scale (255 -> max_pixel_value), see StretchMask
    OUT_VECTOR    // short vector component -> short, limited so it does not point out of the frame
  };

  // parameters of the output conversion
  struct OutParams {
    int nPelLog2;       // OUT_VECTOR: the vectors are in pel units
    bool isXpart;       // OUT_VECTOR: x or y component
    int real_width;     // OUT_VECTOR: the frame size (the upsized grid may be larger)
    int real_height;
    float mask_mul;     // OUT_U16_MASK: max_pixel_value / 255.0f (StretchMask)
  };

private:
  int newwidth;
  int newheight;
  int oldwidth;
  int oldheight;

  // horizontal: output column x = a + (b - a) * hWeight[x], a = src[hOffset[x]], b = src[hOffset1[x]]
  // (hOffset1 = hOffset + 1, or hOffset at the last source column, where the weight is 0)
  int *hOffset;
  int *hOffset1;
  float *hWeight;
  // vertical: output row y = the same blend of the hRows rows vOffset[y] and vOffset1[y] with vWeight[y]
  int *vOffset;
  int *vOffset1;
  float *vWeight;

  // the source rows resized horizontally (oldheight rows of newwidth values), not rounded
  float *hRows;
  int hRowsPitch; // in elements

  // AVX2 horizontal pass: 8 outputs read within the 8 source samples src[hBase[x / 8] + 0..7]
  float *srcRow;  // one source row as float, + 8 padding for the window load
  int *hBase;     // per 8 outputs: the first source sample of the window
  int *hRel;      // hOffset - hBase of the chunk (0..7)
  int *hRel1;     // hOffset1 - hBase of the chunk (0..7)
  bool hWindowOK; // every chunk reads within 8 source samples (upsizing)
#ifdef NEON_INTRINSICS
  uint8_t *hIdx;  // NEON horizontal pass: byte indexes into the 32 byte window, 4 per output;
                  // per 4 outputs: 16 bytes for a (hRel), then 16 bytes for b (hRel1)
#endif

  bool SSE2enabled;
  bool AVX2enabled;
  bool NEONenabled;

  void InitTables();

  template<typename src_t>
  void ResizeH(const src_t *srcp, int src_pitch);

  template<OutKind OUTK, typename dst_t>
  void ResizeV(dst_t *dstp, int dst_pitch, int row_size, int height, const OutParams &p);

public:
  SimpleResize(int _newwidth, int _newheight, int _oldwidth, int _oldheight, long CPUFlags);
  ~SimpleResize();

  // row_size / height: output size (<= the constructor's new size); src_row_size: the source width (old size)
  // pitches in elements, except SimpleResizeDo_uint8_to_uint16: dst_pitch in bytes
  void SimpleResizeDo_uint8_to_uint16(uint8_t *dstp, int dst_row_size, int dst_height, int dst_pitch,
    const uint8_t* srcp, int src_row_size, int src_pitch, int bits_per_pixel);

  void SimpleResizeDo_uint8(uint8_t *dstp,  int dst_row_size, int dst_height, int dst_pitch,
    const uint8_t* srcp, int src_row_size, int src_pitch);

  void SimpleResizeDo_int16(short *dstp, int dst_row_size, int dst_height, int dst_pitch,
    const short* srcp, int src_row_size, int src_pitch, int nPel, bool isXpart, int real_width, int real_height);

};

// SimpleResize_avx2.cpp

// vertical pass of one output row: returns the number of pixels done (a multiple of 16), the rest is done in C
template<SimpleResize::OutKind OUTK, typename dst_t>
int SimpleResize_VRow_avx2(dst_t *dstp, const float *r1, const float *r2, float w, int row_size, int y,
  const SimpleResize::OutParams &p);

// horizontal pass of one grid row: h[x] = a + (b - a) * weight[x], a = src[base[x / 8] + rel[x]],
// b = src[base[x / 8] + rel1[x]]; returns the number of outputs done (a multiple of 8)
int SimpleResize_HRow_avx2(float *h, const float *src, const int *base, const int *rel, const int *rel1, const float *weight, int width);

// SimpleResize_neon.cpp (aarch64): the same as the AVX2 functions, 8 outputs per step in the vertical pass;
// HRow: idx = hIdx (32 bytes per 4 outputs)
template<SimpleResize::OutKind OUTK, typename dst_t>
int SimpleResize_VRow_neon(dst_t *dstp, const float *r1, const float *r2, float w, int row_size, int y,
  const SimpleResize::OutParams &p);

int SimpleResize_HRow_neon(float *h, const float *src, const int *base, const uint8_t *idx, const float *weight, int width);

#endif	// __SIMPLERESIZE__
