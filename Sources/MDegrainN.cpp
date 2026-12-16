

#include "ClipFnc.h"
#include "float16.h"
#include "MDegrain_float.h"
#include "CopyCode.h"
#include	"def.h"
#include	"MDegrainN.h"
#include	"MVDegrain3.h"
#include "MVFrame.h"
#include "MVPlane.h"
#include "MVFilter.h"
#include "profile.h"
#include "SuperParams.h"
#include "PlaneExtend.h"
#include <algorithm>

#ifdef INTEL_INTRINSICS
#include	<emmintrin.h>
#include	<mmintrin.h>
#endif

#include	<cassert>
#include	<cmath>
#include <map>
#include <tuple>
#include <stdint.h>
#include "commonfunctions.h"
#include "BlockSizes.h"
#ifdef NEON_INTRINSICS
#include "MDegrainN_neon.h"
#endif

// out16_type: 
//   0: native 8 or 16
//   2: 8bit in, native16 out
template <typename pixel_t, int blockWidth, int blockHeight, int out16_type>
void DegrainN_C(
  BYTE* pDst, int nDstPitch,
  const BYTE* pSrc, int nSrcPitch,
  const BYTE* pRef[], int Pitch[],
  int Wall[], int trad
)
{
  // for less template, see solution in Degrain1to6_C

  constexpr bool out16 = (out16_type == 2);

  if constexpr (out16)
  {
    // 8 bit base only
    for (int h = 0; h < blockHeight; ++h)
    {
      for (int x = 0; x < blockWidth; ++x)
      {
        int val = pSrc[x] * Wall[0];
        for (int k = 0; k < trad; ++k)
        {
          val += pRef[k * 2][x] * Wall[k * 2 + 1]
            + pRef[k * 2 + 1][x] * Wall[k * 2 + 2];
        }
        reinterpret_cast<uint16_t*>(pDst)[x] = (uint16_t)val;
      }

      pDst += nDstPitch;
      pSrc += nSrcPitch;
      for (int k = 0; k < trad; ++k)
      {
        pRef[k * 2] += Pitch[k * 2];
        pRef[k * 2 + 1] += Pitch[k * 2 + 1];
      }
    }
  }

  else
  {
    typedef typename std::conditional < sizeof(pixel_t) <= 2, int, float>::type target_t;
    constexpr target_t rounder = (sizeof(pixel_t) <= 2) ? 128 : 0;
    constexpr float scaleback = 1.0f / (1 << DEGRAIN_WEIGHT_BITS);

    // Wall: 8 bit. rounding: 128
    for (int h = 0; h < blockHeight; ++h)
    {
      for (int x = 0; x < blockWidth; ++x)
      {
        target_t val = reinterpret_cast<const pixel_t*>(pSrc)[x] * (target_t)Wall[0] + rounder;
        for (int k = 0; k < trad; ++k)
        {
          val += reinterpret_cast<const pixel_t*>(pRef[k * 2])[x] * (target_t)Wall[k * 2 + 1]
            + reinterpret_cast<const pixel_t*>(pRef[k * 2 + 1])[x] * (target_t)Wall[k * 2 + 2];
        }
        if constexpr (sizeof(pixel_t) <= 2)
          reinterpret_cast<pixel_t*>(pDst)[x] = (pixel_t)(val >> 8); // 8-16bit
        else
          reinterpret_cast<pixel_t*>(pDst)[x] = val * scaleback; // 32bit float
      }

      pDst += nDstPitch;
      pSrc += nSrcPitch;
      for (int k = 0; k < trad; ++k)
      {
        pRef[k * 2] += Pitch[k * 2];
        pRef[k * 2 + 1] += Pitch[k * 2 + 1];
      }
    }
  }
}

// As DegrainN_C<float>, the source and reference samples are 16 bit float (half), widened to float, the result
// is written as float (the work frame or the overlap block buffer): the same sums as the float version.
template <int blockWidth, int blockHeight>
static void DegrainN_half_C(
  BYTE* pDst, int nDstPitch,
  const BYTE* pSrc, int nSrcPitch,
  const BYTE* pRef[], int Pitch[],
  int Wall[], int trad
)
{
  constexpr float rounder = 0; // as the float version (also its +0 sign effect)
  constexpr float scaleback = 1.0f / (1 << DEGRAIN_WEIGHT_BITS);
  auto px = [](const BYTE *p, int x) { return half_to_float(reinterpret_cast<const uint16_t *>(p)[x]); };
  for (int h = 0; h < blockHeight; ++h)
  {
    for (int x = 0; x < blockWidth; ++x)
    {
      float val = px(pSrc, x) * (float)Wall[0] + rounder;
      for (int k = 0; k < trad; ++k)
        val += px(pRef[k * 2], x) * (float)Wall[k * 2 + 1] + px(pRef[k * 2 + 1], x) * (float)Wall[k * 2 + 2];
      reinterpret_cast<float*>(pDst)[x] = val * scaleback;
    }
    pDst += nDstPitch;
    pSrc += nSrcPitch;
    for (int k = 0; k < trad; ++k)
    {
      pRef[k * 2] += Pitch[k * 2];
      pRef[k * 2 + 1] += Pitch[k * 2 + 1];
    }
  }
}

// Debug note: DegrainN filter is calling Degrain1-6 instead if ThSAD(C) == ThSAD(C)2.
// To reach DegrainN_ functions, set the above parameters to different values

#ifdef INTEL_INTRINSICS
// out16_type: 
//   0: native 8 or 16
//   2: 8bit in, native16 out
template <int blockWidth, int blockHeight, int out16_type>
void DegrainN_sse2(
  BYTE *pDst, int nDstPitch,
  const BYTE *pSrc, int nSrcPitch,
  const BYTE *pRef[], int Pitch[],
  int Wall[], int trad
)
{
  assert(blockWidth % 4 == 0);
  // only mod4 supported

  constexpr bool out16 = (out16_type == 2);

  const __m128i z = _mm_setzero_si128();

  constexpr bool is_mod8 = blockWidth % 8 == 0;
  constexpr int pixels_at_a_time = is_mod8 ? 8 : 4; // 4 for 4 and 12; 8 for all others 8, 16, 24, 32...

  if constexpr (out16)
  {
    // no rounding

    for (int h = 0; h < blockHeight; ++h)
    {
      for (int x = 0; x < blockWidth; x += pixels_at_a_time)
      {
        __m128i src;
        if (is_mod8) // load 8 pixels
          src = _mm_loadl_epi64((__m128i*) (pSrc + x));
        else // load 4 pixels
          src = _mm_cvtsi32_si128(*(uint32_t*)(pSrc + x));
        __m128i val = _mm_mullo_epi16(_mm_unpacklo_epi8(src, z), _mm_set1_epi16(Wall[0]));
        for (int k = 0; k < trad; ++k)
        {
          __m128i src1, src2;
          if constexpr(is_mod8) // load 8-8 pixels
          {
            src1 = _mm_loadl_epi64((__m128i*) (pRef[k * 2] + x));
            src2 = _mm_loadl_epi64((__m128i*) (pRef[k * 2 + 1] + x));
          }
          else { // 4-4 pixels
            src1 = _mm_cvtsi32_si128(*(uint32_t*)(pRef[k * 2] + x));
            src2 = _mm_cvtsi32_si128(*(uint32_t*)(pRef[k * 2 + 1] + x));
          }
          const __m128i	s1 = _mm_mullo_epi16(_mm_unpacklo_epi8(src1, z), _mm_set1_epi16(Wall[k * 2 + 1]));
          const __m128i	s2 = _mm_mullo_epi16(_mm_unpacklo_epi8(src2, z), _mm_set1_epi16(Wall[k * 2 + 2]));
          val = _mm_add_epi16(val, s1);
          val = _mm_add_epi16(val, s2);
        }
        if constexpr(is_mod8)
          _mm_storeu_si128((__m128i*)(pDst + x * 2), val);
        else
          _mm_storel_epi64((__m128i*)(pDst + x * 2), val);
      }
      pDst += nDstPitch;
      pSrc += nSrcPitch;
      for (int k = 0; k < trad; ++k)
      {
        pRef[k * 2] += Pitch[k * 2];
        pRef[k * 2 + 1] += Pitch[k * 2 + 1];
      }
    }
  }

  else
  {
    // base 8 bit -> 8 bit
    const __m128i o = _mm_set1_epi16(128); // rounding

    for (int h = 0; h < blockHeight; ++h)
    {
      for (int x = 0; x < blockWidth; x += pixels_at_a_time)
      {
        __m128i src;
        if constexpr(is_mod8) // load 8 pixels
          src = _mm_loadl_epi64((__m128i*) (pSrc + x));
        else // load 4 pixels
          src = _mm_cvtsi32_si128(*(uint32_t *)(pSrc + x));

        __m128i val = _mm_add_epi16(_mm_mullo_epi16(_mm_unpacklo_epi8(src, z), _mm_set1_epi16(Wall[0])), o);
        for (int k = 0; k < trad; ++k)
        {
          __m128i src1, src2;
          if constexpr(is_mod8) // load 8-8 pixels
          {
            src1 = _mm_loadl_epi64((__m128i*) (pRef[k * 2] + x));
            src2 = _mm_loadl_epi64((__m128i*) (pRef[k * 2 + 1] + x));
          }
          else { // 4-4 pixels
            src1 = _mm_cvtsi32_si128(*(uint32_t*)(pRef[k * 2] + x));
            src2 = _mm_cvtsi32_si128(*(uint32_t*)(pRef[k * 2 + 1] + x));
          }
          const __m128i s1 = _mm_mullo_epi16(_mm_unpacklo_epi8(src1, z), _mm_set1_epi16(Wall[k * 2 + 1]));
          const __m128i s2 = _mm_mullo_epi16(_mm_unpacklo_epi8(src2, z), _mm_set1_epi16(Wall[k * 2 + 2]));
          val = _mm_add_epi16(val, s1);
          val = _mm_add_epi16(val, s2);
        }
        auto res = _mm_packus_epi16(_mm_srli_epi16(val, 8), z);
        if constexpr(is_mod8) {
          _mm_storel_epi64((__m128i*)(pDst + x), res);
        }
        else {
          *(uint32_t*)(pDst + x) = _mm_cvtsi128_si32(res);
        }
      }

      pDst += nDstPitch;
      pSrc += nSrcPitch;
      for (int k = 0; k < trad; ++k)
      {
        pRef[k * 2] += Pitch[k * 2];
        pRef[k * 2 + 1] += Pitch[k * 2 + 1];
      }
    }
  }
}

template<int blockWidth, int blockHeight, bool lessThan16bits>
#if defined(GCC) || defined(CLANG)
__attribute__((__target__("sse4.1")))
#endif
void DegrainN_16_sse41(
  BYTE* pDst, int nDstPitch,
  const BYTE* pSrc, int nSrcPitch,
  const BYTE* pRef[], int Pitch[],
  int Wall[], int trad
)
{
  assert(blockWidth % 4 == 0);
  // only mod4 supported

  // able to do madd for real 16 bit uint16_t data
  const auto signed16_shifter = _mm_set1_epi16(-32768);
  const auto signed16_shifter_si32 = _mm_set1_epi32(32768 << DEGRAIN_WEIGHT_BITS);

  const __m128i z = _mm_setzero_si128();
  constexpr int SHIFTBACK = DEGRAIN_WEIGHT_BITS;
  constexpr int rounder_i = (1 << SHIFTBACK) / 2;
  // note: DEGRAIN_WEIGHT_BITS is fixed 8 bits, so no rounding occurs on 8 bit in 16 bit out

  __m128i rounder = _mm_set1_epi32(rounder_i); // rounding: 128 (mul by 8 bit wref scale back)

  for (int h = 0; h < blockHeight; ++h)
  {
    for (int x = 0; x < blockWidth; x += 8 / sizeof(uint16_t)) // up to 4 pixels per cycle
    {
      // load 4 pixels
      auto src = _mm_loadl_epi64((__m128i*)(pSrc + x * sizeof(uint16_t)));

      // weights array structure: center, forward1, backward1, forward2, backward2, etc
      //                          Wall[0] Wall[1]   Wall[2]    Wall[3]   Wall[4] ...
      // inputs structure:        pSrc    pRef[0]   pRef[1]    pRef[2]   pRef[3] ...

      __m128i res;
      // make signed when unsigned 16 bit mode
      if constexpr (!lessThan16bits)
        src = _mm_add_epi16(src, signed16_shifter);

      // Interleave Src 0 Src 0 ...
      src = _mm_cvtepu16_epi32(src); // sse4 unpacklo_epi16 w/ zero

      // interleave 0 and center weight
      auto ws = _mm_set1_epi32((0 << 16) + Wall[0]);
      // pSrc[x] * WSrc + 0 * 0
      res = _mm_madd_epi16(src, ws);

      // pRefF[n][x] * WRefF[n] + pRefB[n][x] * WRefB[n]
      for (int k = 0; k < trad; ++k)
      {
        // Interleave SrcF SrcB
        src = _mm_unpacklo_epi16(
          _mm_loadl_epi64((__m128i*)(pRef[k * 2] + x * sizeof(uint16_t))), // from forward
          _mm_loadl_epi64((__m128i*)(pRef[k * 2 + 1] + x * sizeof(uint16_t)))); // from backward
        if constexpr (!lessThan16bits)
          src = _mm_add_epi16(src, signed16_shifter);

        // Interleave Forward and Backward 16 bit weights for madd
        // backward << 16 | forward in a 32 bit
        auto weightBF = _mm_set1_epi32((Wall[k * 2 + 2] << 16) + Wall[k * 2 + 1]);
        res = _mm_add_epi32(res, _mm_madd_epi16(src, weightBF));
      }

      res = _mm_add_epi32(res, rounder); // round

      res = _mm_packs_epi32(_mm_srai_epi32(res, SHIFTBACK), z);
      // make unsigned when unsigned 16 bit mode
      if constexpr (!lessThan16bits)
        res = _mm_add_epi16(res, signed16_shifter);

      // we are supporting only mod4
      // 4, 8, 12, ...
      _mm_storel_epi64((__m128i*)(pDst + x * sizeof(uint16_t)), res);

#if 0
      // sample from MDegrainX, not only mod4
      if constexpr (blockWidth == 6) {
        // special, 4+2
        if (x == 0)
          _mm_storel_epi64((__m128i*)(pDst + x * sizeof(uint16_t)), res);
        else
          *(uint32_t*)(pDst + x * sizeof(uint16_t)) = _mm_cvtsi128_si32(res);
      }
      else if constexpr (blockWidth >= 8 / sizeof(uint16_t)) { // block 4 is already 8 bytes
        // 4, 8, 12, ...
        _mm_storel_epi64((__m128i*)(pDst + x * sizeof(uint16_t)), res);
      }
      else if constexpr (blockWidth == 3) { // blockwidth 3 is 6 bytes
        // x == 0 always
        *(uint32_t*)(pDst) = _mm_cvtsi128_si32(res); // 1-4 bytes
        uint32_t res32 = _mm_cvtsi128_si32(_mm_srli_si128(res, 4)); // 5-8 byte
        *(uint16_t*)(pDst + sizeof(uint32_t)) = (uint16_t)res32; // 2 bytes needed
      }
      else { // blockwidth 2 is 4 bytes
        *(uint32_t*)(pDst + x * sizeof(uint16_t)) = _mm_cvtsi128_si32(res);
      }
#endif

    }

    pDst += nDstPitch;
    pSrc += nSrcPitch;
    for (int k = 0; k < trad; ++k)
    {
      pRef[k * 2] += Pitch[k * 2];
      pRef[k * 2 + 1] += Pitch[k * 2 + 1];
    }
  }

}
#endif // INTEL_INTRINSICS

static void plane_copy_8_to_16_c(uint8_t *dstp, int dstpitch, const uint8_t *srcp, int srcpitch, int width, int height);

// the signature of MDegrainN::DenoiseNFunction
typedef void (DenoiseNHalfFunction)(BYTE *pDst, int nDstPitch, const BYTE *pSrc, int nSrcPitch,
  const BYTE *pRef[], int Pitch[], int Wall[], int trad);

static DenoiseNHalfFunction* get_denoiseN_function_half(int BlockX, int BlockY)
{
  std::map<std::tuple<int, int>, DenoiseNHalfFunction*> func_degrain;
  using std::make_tuple;
#define MAKE_FN(x, y) func_degrain[make_tuple(x, y)] = DegrainN_half_C<x, y>;
  MVTOOLS_BLOCKSIZES(MAKE_FN)
#undef MAKE_FN
  auto it = func_degrain.find(make_tuple(BlockX, BlockY));
  return it != func_degrain.end() ? it->second : nullptr;
}

MDegrainN::DenoiseNFunction* MDegrainN::get_denoiseN_function(int BlockX, int BlockY, int _bits_per_pixel, bool _out16_flag, arch_t arch)
{
  //---------- DENOISE/DEGRAIN
  const int DEGRAIN_TYPE_8BIT = 1;
  const int DEGRAIN_TYPE_8BIT_OUT16 = 4;
  const int DEGRAIN_TYPE_10to14BIT = 8;
  const int DEGRAIN_TYPE_16BIT = 16;
  const int DEGRAIN_TYPE_32BIT = 32;
  // BlkSizeX, BlkSizeY, degrain_type, arch_t
  std::map<std::tuple<int, int, int, arch_t>, DenoiseNFunction*> func_degrain;
  using std::make_tuple;

  int type_to_search;
  if (_bits_per_pixel == 8) {
    if (_out16_flag)
      type_to_search = DEGRAIN_TYPE_8BIT_OUT16;
    else
      type_to_search = DEGRAIN_TYPE_8BIT;
  }
  else if (_bits_per_pixel <= 14)
    type_to_search = DEGRAIN_TYPE_10to14BIT;
  else if (_bits_per_pixel == 16)
    type_to_search = DEGRAIN_TYPE_16BIT;
  else if (_bits_per_pixel == 32)
    type_to_search = DEGRAIN_TYPE_32BIT;
  else
    return nullptr;


  // 8bit C, 8bit out16 C, 10-16 bit C, float C (same for all, no blocksize templates)
#define MAKE_FN(x, y) \
func_degrain[make_tuple(x, y, DEGRAIN_TYPE_8BIT, NO_SIMD)] = DegrainN_C<uint8_t, x, y, 0>; \
func_degrain[make_tuple(x, y, DEGRAIN_TYPE_8BIT_OUT16, NO_SIMD)] = DegrainN_C<uint8_t, x, y, 2>; \
func_degrain[make_tuple(x, y, DEGRAIN_TYPE_10to14BIT, NO_SIMD)] = DegrainN_C<uint16_t, x, y, 0>; \
func_degrain[make_tuple(x, y, DEGRAIN_TYPE_16BIT, NO_SIMD)] = DegrainN_C<uint16_t, x, y, 0>; \
func_degrain[make_tuple(x, y, DEGRAIN_TYPE_32BIT, NO_SIMD)] = DegrainN_C<float, x, y, 0>;
    MVTOOLS_BLOCKSIZES(MAKE_FN) // BlockSizes.h: the same list for all C tables
#undef MAKE_FN
#undef MAKE_FN_LEVEL

#ifdef NEON_INTRINSICS
#define MAKE_FN(x, y) \
func_degrain[make_tuple(x, y, DEGRAIN_TYPE_8BIT, USE_NEON)] = DegrainN_neon<uint8_t, x, y, 0>; \
func_degrain[make_tuple(x, y, DEGRAIN_TYPE_8BIT_OUT16, USE_NEON)] = DegrainN_neon<uint8_t, x, y, 2>; \
func_degrain[make_tuple(x, y, DEGRAIN_TYPE_10to14BIT, USE_NEON)] = DegrainN_neon<uint16_t, x, y, 0>; \
func_degrain[make_tuple(x, y, DEGRAIN_TYPE_16BIT, USE_NEON)] = DegrainN_neon<uint16_t, x, y, 0>; \
func_degrain[make_tuple(x, y, DEGRAIN_TYPE_32BIT, USE_NEON)] = DegrainN_float_neon<x, y>;
    MVTOOLS_BLOCKSIZES(MAKE_FN)
#undef MAKE_FN
#endif

#ifdef INTEL_INTRINSICS
      // and the SSE2 versions for 8 bit
#define MAKE_FN(x, y) \
func_degrain[make_tuple(x, y, DEGRAIN_TYPE_8BIT, USE_SSE2)] = DegrainN_sse2<x, y, 0>; \
func_degrain[make_tuple(x, y, DEGRAIN_TYPE_8BIT_OUT16, USE_SSE2)] = DegrainN_sse2<x, y, 2>; \
func_degrain[make_tuple(x, y, DEGRAIN_TYPE_10to14BIT, USE_SSE41)] = DegrainN_16_sse41<x, y, true>; \
func_degrain[make_tuple(x, y, DEGRAIN_TYPE_16BIT, USE_SSE41)] = DegrainN_16_sse41<x, y, false>;

  MAKE_FN(64, 64)
    MAKE_FN(64, 48)
    MAKE_FN(64, 32)
    MAKE_FN(64, 16)
    MAKE_FN(48, 64)
    MAKE_FN(48, 48)
    MAKE_FN(48, 24)
    MAKE_FN(48, 12)
    MAKE_FN(32, 64)
    MAKE_FN(32, 32)
    MAKE_FN(32, 24)
    MAKE_FN(32, 16)
    MAKE_FN(32, 8)
    MAKE_FN(24, 48)
    MAKE_FN(24, 32)
    MAKE_FN(24, 24)
    MAKE_FN(24, 12)
    MAKE_FN(24, 6)
    MAKE_FN(16, 64)
    MAKE_FN(16, 32)
    MAKE_FN(16, 16)
    MAKE_FN(16, 12)
    MAKE_FN(16, 8)
    MAKE_FN(16, 4)
    MAKE_FN(16, 2)
    MAKE_FN(16, 1)
    MAKE_FN(12, 48)
    MAKE_FN(12, 24)
    MAKE_FN(12, 16)
    MAKE_FN(12, 12)
    MAKE_FN(12, 6)
    MAKE_FN(12, 3) 
    MAKE_FN(8, 32)
    MAKE_FN(8, 16)
    MAKE_FN(8, 8)
    MAKE_FN(8, 4)
    MAKE_FN(8, 2)
    MAKE_FN(8, 1)
    //MAKE_FN(6, 24) // w is mod4 only supported
    //MAKE_FN(6, 12)
    //MAKE_FN(6, 6)
    //MAKE_FN(6, 3)
    MAKE_FN(4, 16)
    MAKE_FN(4, 8)
    MAKE_FN(4, 4)
    MAKE_FN(4, 2)
    MAKE_FN(4, 1)
    //MAKE_FN(3, 6) // w is mod4 only supported
    //MAKE_FN(3, 3)
    //MAKE_FN(2, 4) // no 2 byte width, only C
    //MAKE_FN(2, 2) // no 2 byte width, only C
    //MAKE_FN(2, 1) // no 2 byte width, only C
#undef MAKE_FN
#endif // INTEL_INTRINSICS
#undef MAKE_FN_LEVEL

  DenoiseNFunction* result = nullptr;
  arch_t archlist[] = { USE_NEON, USE_AVX2, USE_AVX, USE_SSE41, USE_SSE2, NO_SIMD };
  int index = 0;
  while (result == nullptr) {
    arch_t current_arch_try = archlist[index++];
    if (current_arch_try > arch) continue;
    result = func_degrain[make_tuple(BlockX, BlockY, type_to_search, current_arch_try)];
    if (result == nullptr && current_arch_try == NO_SIMD)
      break;
  }
  return result;
}



MDegrainN::MDegrainN(
  PClip child, PClip super, PClip mvmulti, int trad,
  sad_t thsad, sad_t thsadc, int yuvplanes, float nlimit, float nlimitc,
  sad_t nscd1, int nscd2, bool isse_flag,
  sad_t thsad2, sad_t thsadc2, bool mt_flag, bool out16_flag, IScriptEnvironment* env_ptr
)
  : GenericVideoFilter(child)
  , MVFilter(mvmulti, "MDegrainN", env_ptr, 1, 0, true) // edge blocks supported
  , _mv_clip_arr()
  , _trad(trad)
  , _yuvplanes(yuvplanes)
  , _nlimit(nlimit)
  , _nlimitc(nlimitc)
  , _super(super)
  , _out16_flag(out16_flag)
  , _mt_flag(mt_flag)
  , _nsupermodeyuv(-1)
  , _overwins()
  , _overwins_uv()
  , _oversluma_ptr(0)
  , _overschroma_ptr(0)
  , _oversluma16_ptr(0)
  , _overschroma16_ptr(0)
  , _oversluma32_ptr(0)
  , _overschroma32_ptr(0)
  , _degrainluma_ptr(0)
  , _degrainchroma_ptr(0)
  , _dst_short()
  , _dst_short_pitch()
  , _dst_int()
  , _dst_int_pitch()
  //,	_usable_flag_arr ()
  //,	_planes_ptr ()
  //,	_dst_ptr_arr ()
  //,	_src_ptr_arr ()
  //,	_dst_pitch_arr ()
  //,	_src_pitch_arr ()
  , _covered_width(0)
  , _covered_height(0)
  , _boundary_cnt_arr()
{
  has_at_least_v8 = true;
  try { env_ptr->CheckVersion(8); }
  catch (const AvisynthError&) { has_at_least_v8 = false; }

  if (trad > MAX_TEMP_RAD)
  {
    env_ptr->ThrowError(
      "MDegrainN: temporal radius too large (max %d)",
      MAX_TEMP_RAD
    );
  }
  else if (trad < 1)
  {
    env_ptr->ThrowError("MDegrainN: temporal radius must be at least 1.");
  }

  _mv_clip_arr.resize(_trad * 2);
  for (int k = 0; k < _trad * 2; ++k)
  {
    _mv_clip_arr[k]._clip_sptr = SharedPtr <MVClip>(
      new MVClip(mvmulti, nscd1, nscd2, env_ptr, _trad * 2, k)
      );

    static const char *name_0[2] = { "mvbw", "mvfw" };
    char txt_0[127 + 1];
    snprintf(txt_0, sizeof(txt_0), "%s%d", name_0[k & 1], 1 + k / 2);
    CheckSimilarity(*(_mv_clip_arr[k]._clip_sptr), txt_0, env_ptr);
  }

  const sad_t mv_thscd1 = _mv_clip_arr[0]._clip_sptr->GetThSCD1();
  thsad = (uint64_t)thsad   * mv_thscd1 / nscd1;	// normalize to block SAD
  thsadc = (uint64_t)thsadc  * mv_thscd1 / nscd1;	// chroma
  thsad2 = (uint64_t)thsad2  * mv_thscd1 / nscd1;
  thsadc2 = (uint64_t)thsadc2 * mv_thscd1 / nscd1;

  const ::VideoInfo &vi_super = _super->GetVideoInfo();

  if (!vi.IsSameColorspace(_super->GetVideoInfo()))
    env_ptr->ThrowError("MDegrainN: source and super clip video format is different!");

  // v2.7.39- make subsampling independent from motion vector's origin:
  // because xRatioUV and yRatioUV: in MVFilter, property of motion vectors
  xRatioUV_super = 1;
  yRatioUV_super = 1;
  if (!ClipFnc::is_grey(vi) && !vi.IsRGB()) {
    xRatioUV_super = (1 << vi.GetPlaneWidthSubsampling(PLANAR_U));
    yRatioUV_super = (1 << vi.GetPlaneHeightSubsampling(PLANAR_U));
  }
  nLogxRatioUV_super = ilog2(xRatioUV_super);
  nLogyRatioUV_super = ilog2(yRatioUV_super);

  pixelsize_super = vi_super.ComponentSize(); // of MVFilter
  bits_per_pixel_super = vi_super.BitsPerComponent();

  _cpuFlags = isse_flag ? env_ptr->GetCPUFlags() : 0;

// get parameters of prepared super clip - v2.0
  const SuperParams params = GetSuperParams(vi_super);
  const int nHeightS = params.nHeight;
  const int nSuperHPad = params.nHPad;
  const int nSuperVPad = params.nVPad;
  const int nSuperPel = params.nPel;
  const int nSuperLevels = params.nLevels;
  _nsupermodeyuv = params.nModeYUV;

  // no need for SAD scaling, it is coming from the mv clip analysis. nSCD1 is already scaled in MVClip constructor
  /* must be good from 2.7.13.22
  thsad = sad_t(thsad / 255.0 * ((1 << bits_per_pixel) - 1));
  thsadc = sad_t(thsadc / 255.0 * ((1 << bits_per_pixel) - 1));
  thsad2 = sad_t(thsad2 / 255.0 * ((1 << bits_per_pixel) - 1));
  thsadc2 = sad_t(thsadc2 / 255.0 * ((1 << bits_per_pixel) - 1));
  */

  for (int k = 0; k < _trad * 2; ++k)
  {
    MvClipInfo &c_info = _mv_clip_arr[k];

    // the super planes are built for the layout size: the frame plus the MSuper edgepad extension (SuperParams.h)
    c_info._gof_sptr = SharedPtr <MVGroupOfFrames>(new MVGroupOfFrames(
      nSuperLevels,
      params.LayoutWidth(),
      params.LayoutHeight(),
      nSuperPel,
      nSuperHPad,
      nSuperVPad,
      _nsupermodeyuv,
      _cpuFlags,
      xRatioUV_super,
      yRatioUV_super,
      pixelsize_super,
      bits_per_pixel_super,
      mt_flag
    ));

    // Computes the SAD thresholds for this source frame, a cosine-shaped
    // smooth transition between thsad(c) and thsad(c)2.
    const int		d = k / 2 + 1;
    c_info._thsad = ClipFnc::interpolate_thsad(thsad, thsad2, d, _trad);
    c_info._thsadc = ClipFnc::interpolate_thsad(thsadc, thsadc2, d, _trad);
    c_info._thsad_sq = double(c_info._thsad) * double(c_info._thsad);
    c_info._thsadc_sq = double(c_info._thsadc) * double(c_info._thsadc);
  }

  pixelsize_super_shift = ilog2(pixelsize_super);

  // params.nWidth / nHeight: the real frame size, without the edgepad extension of the super planes
  if (nHeight != nHeightS
    || nHeight != vi.height
    || nWidth != params.nWidth
    || nWidth != vi.width
    || nPel != nSuperPel)
  {
    env_ptr->ThrowError("MDegrainN : wrong source or super frame size");
  }

  // Blocks beyond the frame edge (MOTION_EDGE_BLOCKS): the reference blocks of the edge blocks reach into the edge
  // padding of the super clip given here; without enough padding only the blocks inside the frame are processed.
  {
    const int grid_w = nBlkX * (nBlkSizeX - nOverlapX) + nOverlapX;
    const int grid_h = nBlkY * (nBlkSizeY - nOverlapY) + nOverlapY;
    edge_ext = false;
    nBlkXP = nBlkX;
    nBlkYP = nBlkY;
    if (grid_w > nWidth || grid_h > nHeight)
    {
      if (params.nEdgePadX >= grid_w - nWidth && params.nEdgePadY >= grid_h - nHeight)
        edge_ext = true;
      else
      {
        nBlkXP = std::min(nBlkX, (nWidth - nOverlapX) / (nBlkSizeX - nOverlapX));
        nBlkYP = std::min(nBlkY, (nHeight - nOverlapY) / (nBlkSizeY - nOverlapY));
      }
    }
    nWidthP = edge_ext ? grid_w : nWidth;
    nHeightP = edge_ext ? grid_h : nHeight;
    // source frame format, processing size
    vi_src_ext = vi;
    vi_src_ext.width = nWidthP;
    vi_src_ext.height = nHeightP;
  }

  if (out16_flag) {
    if (pixelsize != 1 || pixelsize_super != 1)
      env_ptr->ThrowError("MDegrainN : out16 flag only for 8 bit sources");
    if (!vi.IsY8() && !vi.IsYV12() && !vi.IsYV16() && !vi.IsYV24())
      env_ptr->ThrowError("MDegrainN : only YV8, YV12, YV16 or YV24 allowed for out16");
  }

  // output can be different bit depth from input
  pixelsize_output = pixelsize_super;
  bits_per_pixel_output = bits_per_pixel_super;
  pixelsize_output_shift = pixelsize_super_shift;
  if (out16_flag) {
    pixelsize_output = sizeof(uint16_t);
    bits_per_pixel_output = 16;
    pixelsize_output_shift = ilog2(pixelsize_output);
  }
  half_flag = vi.IsFloat16();
  if (half_flag) { // the float work frame
    pixelsize_output = sizeof(float);
    bits_per_pixel_output = 32;
    pixelsize_output_shift = ilog2(pixelsize_output);
  }
  widen_flag = out16_flag || half_flag;
  plane_copy_widen = half_flag ? get_half_to_float_plane_function(_cpuFlags) : plane_copy_8_to_16_c;

  _dst_short_pitch = ((nWidthP + 15) / 16) * 16;
  _dst_int_pitch = _dst_short_pitch;
  if (nOverlapX > 0 || nOverlapY > 0)
  {
    _overwins = std::unique_ptr <OverlapWindows>(
      new OverlapWindows(nBlkSizeX, nBlkSizeY, nOverlapX, nOverlapY)
      );
    _overwins_uv = std::unique_ptr <OverlapWindows>(new OverlapWindows(
      nBlkSizeX >> nLogxRatioUV_super, nBlkSizeY >> nLogyRatioUV_super,
      nOverlapX >> nLogxRatioUV_super, nOverlapY >> nLogyRatioUV_super
    ));
    if (pixelsize_output > 1)
    {
      _dst_int.resize(_dst_int_pitch * nHeightP);
    }
    else
    {
      _dst_short.resize(_dst_short_pitch * nHeightP);
    }
  }
  if (nOverlapY > 0)
  {
    _boundary_cnt_arr.resize(nBlkY);
  }

    // in overlaps.h
    // OverlapsFunction
    // in M(V)DegrainX: DenoiseXFunction
  arch_t arch;
#ifdef NEON_INTRINSICS
  if ((_cpuFlags & CPUF_ARM_NEON) != 0)
    arch = USE_NEON;
  else
#endif
  if ((_cpuFlags & CPUF_AVX2) != 0)
    arch = USE_AVX2;
  else if ((_cpuFlags & CPUF_AVX) != 0)
    arch = USE_AVX;
  else if ((_cpuFlags & CPUF_SSE4_1) != 0)
    arch = USE_SSE41;
  else if ((_cpuFlags & CPUF_SSE2) != 0)
    arch = USE_SSE2;
  else
    arch = NO_SIMD;

// C only -> NO_SIMD
  _oversluma_ptr = get_overlaps_function(nBlkSizeX, nBlkSizeY, sizeof(uint8_t), arch);
  _overschroma_ptr = get_overlaps_function(nBlkSizeX / xRatioUV_super, nBlkSizeY / yRatioUV_super, sizeof(uint8_t), arch);

  _oversluma16_ptr = get_overlaps_function(nBlkSizeX, nBlkSizeY, sizeof(uint16_t), arch);
  _overschroma16_ptr = get_overlaps_function(nBlkSizeX >> nLogxRatioUV_super, nBlkSizeY >> nLogyRatioUV_super, sizeof(uint16_t), arch);

  _oversluma32_ptr = get_overlaps_function(nBlkSizeX, nBlkSizeY, sizeof(float), arch);
  _overschroma32_ptr = get_overlaps_function(nBlkSizeX >> nLogxRatioUV_super, nBlkSizeY >> nLogyRatioUV_super, sizeof(float), arch);
  // the float overlap accumulation (float sources, and the float block buffer of half sources): AVX2
  if (OverlapsFunction *f = get_overlaps_float_simd(nBlkSizeX, nBlkSizeY, _cpuFlags))
    _oversluma32_ptr = f;
  if (OverlapsFunction *f = get_overlaps_float_simd(nBlkSizeX >> nLogxRatioUV_super, nBlkSizeY >> nLogyRatioUV_super, _cpuFlags))
    _overschroma32_ptr = f;

  _degrainluma_ptr = get_denoiseN_function(nBlkSizeX, nBlkSizeY, bits_per_pixel_super, out16_flag, arch);
  _degrainchroma_ptr = get_denoiseN_function(nBlkSizeX / xRatioUV_super, nBlkSizeY / yRatioUV_super, bits_per_pixel_super, out16_flag, arch);
  if (half_flag) {
    _degrainluma_ptr = get_denoiseN_function_half(nBlkSizeX, nBlkSizeY);
    _degrainchroma_ptr = get_denoiseN_function_half(nBlkSizeX / xRatioUV_super, nBlkSizeY / yRatioUV_super);
  }
  // 32 bit float and 16 bit float (half) sources: the SIMD kernels when the CPU has them (MDegrain_float.h)
  if (half_flag || pixelsize_super == 4) {
    if (DegrainNFloatFunction *f = get_degrainN_float_simd(nBlkSizeX, nBlkSizeY, half_flag, _cpuFlags))
      _degrainluma_ptr = f;
    if (DegrainNFloatFunction *f = get_degrainN_float_simd(nBlkSizeX / xRatioUV_super, nBlkSizeY / yRatioUV_super, half_flag, _cpuFlags))
      _degrainchroma_ptr = f;
  }

  if (nBlkSizeX % xRatioUV_super || nBlkSizeY % yRatioUV_super)
    env_ptr->ThrowError("MDegrainN : block size %dx%d is not a multiple of the chroma subsampling (%dx%d)", nBlkSizeX, nBlkSizeY, xRatioUV_super, yRatioUV_super);
  if (!_oversluma_ptr)
    env_ptr->ThrowError("MDegrainN : no valid _oversluma_ptr function for %dx%d, pixelsize=%d, out16=%d", nBlkSizeX, nBlkSizeY, pixelsize_super, (int)out16_flag);
  if (!_overschroma_ptr)
    env_ptr->ThrowError("MDegrainN : no valid _overschroma_ptr function for %dx%d, pixelsize=%d, out16=%d", nBlkSizeX, nBlkSizeY, pixelsize_super, (int)out16_flag);
  if (!_degrainluma_ptr)
    env_ptr->ThrowError("MDegrainN : no valid _degrainluma_ptr function for %dx%d, pixelsize=%d, out16=%d", nBlkSizeX, nBlkSizeY, pixelsize_super, (int)out16_flag);
  if (!_degrainchroma_ptr)
    env_ptr->ThrowError("MDegrainN : no valid _degrainchroma_ptr function for %dx%d, pixelsize=%d, out16=%d", nBlkSizeX, nBlkSizeY, pixelsize_super, (int)out16_flag);

#ifdef INTEL_INTRINSICS
  if ((_cpuFlags & CPUF_SSE2) != 0)
  {
    if (half_flag)
      LimitFunction = LimitChanges_srchalf_targetfloat_c;
    else if(out16_flag)
      LimitFunction = LimitChanges_src8_target16_c; // todo SSE2
    else if (pixelsize_super == 1)
      LimitFunction = LimitChanges_sse2_new<uint8_t>;
    else if (pixelsize_super == 2) { // pixelsize_super == 2
      LimitFunction = LimitChanges_sse2_new<uint16_t>;
    }
    else {
      LimitFunction = LimitChanges_float_c; // no SSE2
    }
  }
  else
#endif // INTEL_INTRINSICS
  {
    if (half_flag)
      LimitFunction = LimitChanges_srchalf_targetfloat_c;
    else if (out16_flag)
      LimitFunction = LimitChanges_src8_target16_c; // todo SSE2
    else if (pixelsize_super == 1)
      LimitFunction = LimitChanges_c<uint8_t>;
    else if (pixelsize_super == 2)
      LimitFunction = LimitChanges_c<uint16_t>;
    else
      LimitFunction = LimitChanges_float_c;
  }
  // 32 bit float and 16 bit float (half) sources: the SIMD limit (MDegrain_float.h)
  if (half_flag || (pixelsize_super == 4 && !out16_flag)) {
    if (LimitFunction_t *f = get_limit_float_simd(half_flag, _cpuFlags))
      LimitFunction = f;
  }

  //---------- end of functions

  // The 16 bit output frames are declared as Y16, YUV420P16, YUV422P16, YUV444P16. A host without these formats
  // (classic Avisynth 2.6) gets here only with lsb=true (Interface.cpp refuses out16=true there): the frames are
  // declared as the 8 bit format of the same subsampling with double width instead. Each row then holds the bytes of
  // the 16 bit row, chroma included, the processing writes them as before, and Stacked16 reads them as uint16_t.
  const bool out16_as_8bit_double_width = out16_flag && !ClipFnc::host_has_high_bit_depth(env_ptr);
  if (out16_as_8bit_double_width) // Do favour to classic Avisynth 2.6 users.
    vi.width *= 2;
  else if (out16_flag) {
    if (vi.IsY8())
      vi.pixel_type = VideoInfo::CS_Y16;
    else if (vi.IsYV12())
      vi.pixel_type = VideoInfo::CS_YUV420P16;
    else if (vi.IsYV16())
      vi.pixel_type = VideoInfo::CS_YUV422P16;
    else if (vi.IsYV24())
      vi.pixel_type = VideoInfo::CS_YUV444P16;
  }
  if (half_flag) {
    vi_work = vi;
    vi_work.pixel_type = (vi.pixel_type & ~VideoInfo::CS_Sample_Bits_Mask) | VideoInfo::CS_Sample_Bits_32;
  }
  // output frame format, processing size
  vi_dst_ext = half_flag ? vi_work : vi;
  vi_dst_ext.width = out16_as_8bit_double_width ? nWidthP * 2 : nWidthP;
  vi_dst_ext.height = nHeightP;
}



MDegrainN::~MDegrainN()
{
  // Nothing
}

static void plane_copy_8_to_16_c(uint8_t *dstp, int dstpitch, const uint8_t *srcp, int srcpitch, int width, int height)
{
  for (int y = 0; y < height; y++) {
    for (int x = 0; x < width; x++) {
      reinterpret_cast<uint16_t *>(dstp)[x] = srcp[x] << 8;
    }
    dstp += dstpitch;
    srcp += srcpitch;
  }
}


::PVideoFrame __stdcall MDegrainN::GetFrame(int n, ::IScriptEnvironment* env_ptr)
{
  _covered_width = nBlkXP * (nBlkSizeX - nOverlapX) + nOverlapX;
  _covered_height = nBlkYP * (nBlkSizeY - nOverlapY) + nOverlapY;

  const BYTE * pRef[MAX_TEMP_RAD * 2][3];
  int nRefPitches[MAX_TEMP_RAD * 2][3];

  for (int k2 = 0; k2 < _trad * 2; ++k2)
  {
    // reorder ror regular frames order in v2.0.9.2
    const int k = reorder_ref(k2);

    // v2.0.9.2 - it seems we do not need in vectors clip anymore when we
    // finished copying them to fakeblockdatas
    MVClip &mv_clip = *(_mv_clip_arr[k]._clip_sptr);
    ::PVideoFrame mv = mv_clip.GetFrame(n, env_ptr);
    mv_clip.Update(mv, env_ptr);
    _usable_flag_arr[k] = mv_clip.IsUsable();
  }

  PVideoFrame src = child->GetFrame(n, env_ptr);
  PVideoFrame dst = has_at_least_v8 ? env_ptr->NewVideoFrameP(vi, &src) : env_ptr->NewVideoFrame(vi); // frame property support
  // half: everything is written into the float work frame, dst gets it rounded at the end
  PVideoFrame dstHalf;
  if (half_flag) {
    dstHalf = dst;
    dst = env_ptr->NewVideoFrame(vi_work);
  }

  _dst_ptr_arr[0] = YWPLAN(dst);
  _dst_ptr_arr[1] = UWPLAN(dst);
  _dst_ptr_arr[2] = VWPLAN(dst);
  _dst_pitch_arr[0] = YPITCH(dst);
  _dst_pitch_arr[1] = UPITCH(dst);
  _dst_pitch_arr[2] = VPITCH(dst);
  _src_ptr_arr[0] = YRPLAN(src);
  _src_ptr_arr[1] = URPLAN(src);
  _src_ptr_arr[2] = VRPLAN(src);
  _src_pitch_arr[0] = YPITCH(src);
  _src_pitch_arr[1] = UPITCH(src);
  _src_pitch_arr[2] = VPITCH(src);

  // Blocks beyond the frame edge with enough super padding (edge_ext): the planes are processed on frames of the
  // block grid size. The source frame is extended by repeating its edge pixels (as the super padding does), the
  // result is cropped back into dst at the end. Everything else works as for a frame covered by whole blocks.
  const int planecount = ClipFnc::is_grey(vi) ? 1 : 3;
  PVideoFrame srcExt, dstExt;
  if (edge_ext)
  {
    srcExt = extend_frame(src, vi_src_ext, nWidth, nHeight, planecount, nLogxRatioUV_super, nLogyRatioUV_super, env_ptr);
    dstExt = env_ptr->NewVideoFrame(vi_dst_ext);
    _dst_ptr_arr[0] = YWPLAN(dstExt);
    _dst_ptr_arr[1] = UWPLAN(dstExt);
    _dst_ptr_arr[2] = VWPLAN(dstExt);
    _dst_pitch_arr[0] = YPITCH(dstExt);
    _dst_pitch_arr[1] = UPITCH(dstExt);
    _dst_pitch_arr[2] = VPITCH(dstExt);
    _src_ptr_arr[0] = YRPLAN(srcExt);
    _src_ptr_arr[1] = URPLAN(srcExt);
    _src_ptr_arr[2] = VRPLAN(srcExt);
    _src_pitch_arr[0] = YPITCH(srcExt);
    _src_pitch_arr[1] = UPITCH(srcExt);
    _src_pitch_arr[2] = VPITCH(srcExt);
  }

  ::PVideoFrame ref[MAX_TEMP_RAD * 2];

  for (int k2 = 0; k2 < _trad * 2; ++k2)
  {
    // reorder ror regular frames order in v2.0.9.2
    const int k = reorder_ref(k2);
    MVClip &mv_clip = *(_mv_clip_arr[k]._clip_sptr);
    mv_clip.use_ref_frame(ref[k], _usable_flag_arr[k], _super, n, env_ptr);
  }

  for (int k2 = 0; k2 < _trad * 2; ++k2)
  {
    const int k = reorder_ref(k2);
    if (_usable_flag_arr[k])
    {
      pRef[k][0] = YRPLAN(ref[k]);
      pRef[k][1] = URPLAN(ref[k]);
      pRef[k][2] = VRPLAN(ref[k]);
      nRefPitches[k][0] = YPITCH(ref[k]);
      nRefPitches[k][1] = UPITCH(ref[k]);
      nRefPitches[k][2] = VPITCH(ref[k]);
    }
  }

  memset(_planes_ptr, 0, _trad * 2 * sizeof(_planes_ptr[0]));

  for (int k2 = 0; k2 < _trad * 2; ++k2)
  {
    const int k = reorder_ref(k2);
    MVGroupOfFrames &gof = *(_mv_clip_arr[k]._gof_sptr);
    gof.Update(
      _yuvplanes,
      const_cast <BYTE *> (pRef[k][0]), nRefPitches[k][0],
      const_cast <BYTE *> (pRef[k][1]), nRefPitches[k][1],
      const_cast <BYTE *> (pRef[k][2]), nRefPitches[k][2]
    );
    if (_yuvplanes & YPLANE)
    {
      _planes_ptr[k][0] = gof.GetFrame(0)->GetPlane(YPLANE);
    }
    if (_yuvplanes & UPLANE)
    {
      _planes_ptr[k][1] = gof.GetFrame(0)->GetPlane(UPLANE);
    }
    if (_yuvplanes & VPLANE)
    {
      _planes_ptr[k][2] = gof.GetFrame(0)->GetPlane(VPLANE);
    }
  }

  PROFILE_START(MOTION_PROFILE_COMPENSATION);

  //-------------------------------------------------------------------------
  // LUMA plane Y

  if ((_yuvplanes & YPLANE) == 0)
  {
    if (widen_flag) {
      // the source widened to the output type (8 -> 16 bit, half -> float)
      plane_copy_widen(_dst_ptr_arr[0], _dst_pitch_arr[0],
        _src_ptr_arr[0], _src_pitch_arr[0],
        nWidthP, nHeightP);
    }
    else {
      BitBlt(
        _dst_ptr_arr[0], _dst_pitch_arr[0],
        _src_ptr_arr[0], _src_pitch_arr[0],
        nWidthP << pixelsize_super_shift, nHeightP
      );
    }
  }
  else
  {
    Slicer slicer(_mt_flag);

    if (nOverlapX == 0 && nOverlapY == 0)
    {
      slicer.start(
        nBlkYP,
        *this,
        &MDegrainN::process_luma_normal_slice
      );
      slicer.wait();
    }

    // Overlap
    else
    {
      uint16_t *pDstShort = (_dst_short.empty()) ? 0 : &_dst_short[0];
      int *pDstInt = (_dst_int.empty()) ? 0 : &_dst_int[0];

      if (pixelsize_output > 1)
      {
        MemZoneSet(
          reinterpret_cast <unsigned char *> (pDstInt), 0,
          _covered_width * sizeof(int), _covered_height, 0, 0, _dst_int_pitch * sizeof(int)
        );
      }
      else
      {
        MemZoneSet(
          reinterpret_cast <unsigned char *> (pDstShort), 0,
          _covered_width * sizeof(short), _covered_height, 0, 0, _dst_short_pitch * sizeof(short)
        );
      }

      if (nOverlapY > 0)
      {
        // Do not memset the atomic counters: they are not trivially copyable.
        for (conc::AtomicInt <int> &cnt : _boundary_cnt_arr)
        {
          cnt = 0;
        }
      }

      slicer.start(
        nBlkYP,
        *this,
        &MDegrainN::process_luma_overlap_slice,
        2
      );
      slicer.wait();
      // fixme: SSE versions from ShortToBytes family like in MDegrain3
      if (_out16_flag)
      {
        Short2Bytes_Int32toWord16(
          (uint16_t *)_dst_ptr_arr[0], _dst_pitch_arr[0],
          &_dst_int[0], _dst_int_pitch,
          _covered_width, _covered_height,
          bits_per_pixel_output
        );
      }
      else if(pixelsize_output == 1)
      {
        Short2Bytes(
          _dst_ptr_arr[0], _dst_pitch_arr[0],
          &_dst_short[0], _dst_short_pitch,
          _covered_width, _covered_height
        );
      }
      else if (pixelsize_output == 2)
      {
        Short2Bytes_Int32toWord16(
          (uint16_t *)_dst_ptr_arr[0], _dst_pitch_arr[0],
          &_dst_int[0], _dst_int_pitch,
          _covered_width, _covered_height,
          bits_per_pixel_output
        );
      }
      else if (pixelsize_output == 4)
      {
        Short2Bytes_FloatInInt32ArrayToFloat(
          (float *)_dst_ptr_arr[0], _dst_pitch_arr[0],
          (float *)&_dst_int[0], _dst_int_pitch,
          _covered_width, _covered_height
        );
      }
      if (_covered_width < nWidthP)
      {
        if (widen_flag) {
          // the source widened to the output type (8 -> 16 bit, half -> float)
          plane_copy_widen(_dst_ptr_arr[0] + (_covered_width << pixelsize_output_shift), _dst_pitch_arr[0],
            _src_ptr_arr[0] + (_covered_width << pixelsize_super_shift), _src_pitch_arr[0],
            nWidthP - _covered_width, _covered_height
          );
        }
        else {
          BitBlt(
            _dst_ptr_arr[0] + (_covered_width << pixelsize_super_shift), _dst_pitch_arr[0],
            _src_ptr_arr[0] + (_covered_width << pixelsize_super_shift), _src_pitch_arr[0],
            (nWidthP - _covered_width) << pixelsize_super_shift, _covered_height
          );
        }
      }
      if (_covered_height < nHeightP) // bottom noncovered region
      {
        if (widen_flag) {
          // the source widened to the output type (8 -> 16 bit, half -> float)
          plane_copy_widen(_dst_ptr_arr[0] + _covered_height * _dst_pitch_arr[0], _dst_pitch_arr[0],
            _src_ptr_arr[0] + _covered_height * _src_pitch_arr[0], _src_pitch_arr[0],
            nWidthP, nHeightP - _covered_height
          );
        }
        else {
          BitBlt(
            _dst_ptr_arr[0] + _covered_height * _dst_pitch_arr[0], _dst_pitch_arr[0],
            _src_ptr_arr[0] + _covered_height * _src_pitch_arr[0], _src_pitch_arr[0],
            nWidthP << pixelsize_super_shift, nHeightP - _covered_height
          );
        }
      }
    }	// overlap - end

    if (_nlimit < 255)
    {
      // limit is 0-255 relative, for any bit depth
      float realLimit;
      if (pixelsize_output <= 2)
        realLimit = _nlimit * (1 << (bits_per_pixel_output - 8));
      else
        realLimit = _nlimit / 255.0f;
      LimitFunction(_dst_ptr_arr[0], _dst_pitch_arr[0],
        _src_ptr_arr[0], _src_pitch_arr[0],
        nWidthP, nHeightP,
        realLimit
      );
    }
  }

  //-------------------------------------------------------------------------
  // CHROMA planes

  if (!ClipFnc::is_grey(vi)) // Y, YA: no U/V planes (for YA the U/V pointers are not valid)
  {
    process_chroma <1>(UPLANE & _nsupermodeyuv);
    process_chroma <2>(VPLANE & _nsupermodeyuv);
  }

  //-------------------------------------------------------------------------


  PROFILE_STOP(MOTION_PROFILE_COMPENSATION);

  if (edge_ext)
    crop_frame_into(dst, dstExt, nWidth, nHeight, planecount, nLogxRatioUV_super, nLogyRatioUV_super, pixelsize_output, env_ptr);

  if (half_flag) {
    static const int planes[3] = { PLANAR_Y, PLANAR_U, PLANAR_V };
    for (int p = 0; p < planecount; p++)
      get_float_to_half_plane_function(_cpuFlags)(dstHalf->GetWritePtr(planes[p]), dstHalf->GetPitch(planes[p]),
        dst->GetReadPtr(planes[p]), dst->GetPitch(planes[p]), dstHalf->GetRowSize(planes[p]) / sizeof(uint16_t), dstHalf->GetHeight(planes[p]));
    dst = dstHalf;
  }

  ClipFnc::copy_alpha(dst, src, vi, env_ptr);
  return (dst);
}



// Fn...F1 B1...Bn
int MDegrainN::reorder_ref(int index) const
{
  assert(index >= 0);
  assert(index < _trad * 2);

  const int k = (index < _trad)
    ? (_trad - index) * 2 - 1
    : (index - _trad) * 2;

  return (k);
}



template <int P>
void	MDegrainN::process_chroma(int plane_mask)
{
  if ((_yuvplanes & plane_mask) == 0)
  {
    if (widen_flag) {
      // the source widened to the output type (8 -> 16 bit, half -> float)
      plane_copy_widen(_dst_ptr_arr[P], _dst_pitch_arr[P],
        _src_ptr_arr[P], _src_pitch_arr[P],
        nWidthP >> nLogxRatioUV_super, nHeightP >> nLogyRatioUV_super
      );
    }
    else {
      BitBlt(
        _dst_ptr_arr[P], _dst_pitch_arr[P],
        _src_ptr_arr[P], _src_pitch_arr[P],
        (nWidthP >> nLogxRatioUV_super) << pixelsize_super_shift, nHeightP >> nLogyRatioUV_super
      );
    }
  }

  else
  {
    Slicer slicer(_mt_flag);

    if (nOverlapX == 0 && nOverlapY == 0)
    {
      slicer.start(
        nBlkYP,
        *this,
        &MDegrainN::process_chroma_normal_slice <P>
      );
      slicer.wait();
    }

    // Overlap
    else
    {
      uint16_t * pDstShort = (_dst_short.empty()) ? 0 : &_dst_short[0];
      int * pDstInt = (_dst_int.empty()) ? 0 : &_dst_int[0];

      if (pixelsize_output > 1)
      {
        MemZoneSet(
          reinterpret_cast <unsigned char *> (pDstInt), 0,
          (_covered_width * sizeof(int)) >> nLogxRatioUV_super, _covered_height >> nLogyRatioUV_super,
          0, 0, _dst_int_pitch * sizeof(int)
        );
      }
      else
      {  
        MemZoneSet(
          reinterpret_cast <unsigned char *> (pDstShort), 0,
          (_covered_width * sizeof(short)) >> nLogxRatioUV_super, _covered_height >> nLogyRatioUV_super,
          0, 0, _dst_short_pitch * sizeof(short)
        );
      }

      if (nOverlapY > 0)
      {
        // Do not memset the atomic counters: they are not trivially copyable.
        for (conc::AtomicInt <int> &cnt : _boundary_cnt_arr)
        {
          cnt = 0;
        }
      }

      slicer.start(
        nBlkYP,
        *this,
        &MDegrainN::process_chroma_overlap_slice <P>,
        2
      );
      slicer.wait();
      
      if (_out16_flag)
      {
        Short2Bytes_Int32toWord16(
          (uint16_t *)_dst_ptr_arr[P], _dst_pitch_arr[P],
          &_dst_int[0], _dst_int_pitch,
          _covered_width >> nLogxRatioUV_super, _covered_height >> nLogyRatioUV_super,
          bits_per_pixel_output
        );
      }
      else if (pixelsize_output == 1)
      {
        Short2Bytes(
          _dst_ptr_arr[P], _dst_pitch_arr[P],
          &_dst_short[0], _dst_short_pitch,
          _covered_width >> nLogxRatioUV_super, _covered_height >> nLogyRatioUV_super
        );
      }
      else if (pixelsize_output == 2)
      {
        Short2Bytes_Int32toWord16(
          (uint16_t *)_dst_ptr_arr[P], _dst_pitch_arr[P],
          &_dst_int[0], _dst_int_pitch,
          _covered_width >> nLogxRatioUV_super, _covered_height >> nLogyRatioUV_super,
          bits_per_pixel_output
        );
      }
      else if (pixelsize_output == 4)
      {
        Short2Bytes_FloatInInt32ArrayToFloat(
          (float *)_dst_ptr_arr[P], _dst_pitch_arr[P],
          (float *)&_dst_int[0], _dst_int_pitch,
          _covered_width >> nLogxRatioUV_super, _covered_height >> nLogyRatioUV_super
        );
      }

      if (_covered_width < nWidthP)
      {
        if (widen_flag) {
          // the source widened to the output type (8 -> 16 bit, half -> float)
          plane_copy_widen(_dst_ptr_arr[P] + ((_covered_width >> nLogxRatioUV_super) << pixelsize_output_shift), _dst_pitch_arr[P],
            _src_ptr_arr[P] + ((_covered_width >> nLogxRatioUV_super) << pixelsize_super_shift), _src_pitch_arr[P],
            (nWidthP - _covered_width) >> nLogxRatioUV_super, _covered_height >> nLogyRatioUV_super
          );
        }
        else {
          BitBlt(
            _dst_ptr_arr[P] + ((_covered_width >> nLogxRatioUV_super) << pixelsize_super_shift), _dst_pitch_arr[P],
            _src_ptr_arr[P] + ((_covered_width >> nLogxRatioUV_super) << pixelsize_super_shift), _src_pitch_arr[P],
            ((nWidthP - _covered_width) >> nLogxRatioUV_super) << pixelsize_super_shift, _covered_height >> nLogyRatioUV_super
          );
        }
      }
      if (_covered_height < nHeightP) // bottom noncovered region
      {
        if (widen_flag) {
          // the source widened to the output type (8 -> 16 bit, half -> float)
          plane_copy_widen(_dst_ptr_arr[P] + (_dst_pitch_arr[P] * (_covered_height >> nLogyRatioUV_super)), _dst_pitch_arr[P],
            _src_ptr_arr[P] + (_src_pitch_arr[P] * (_covered_height >> nLogyRatioUV_super)), _src_pitch_arr[P],
            nWidthP >> nLogxRatioUV_super, ((nHeightP - _covered_height) >> nLogyRatioUV_super)
          );
        }
        else {
          BitBlt(
            _dst_ptr_arr[P] + (_dst_pitch_arr[P] * (_covered_height >> nLogyRatioUV_super)), _dst_pitch_arr[P],
            _src_ptr_arr[P] + (_src_pitch_arr[P] * (_covered_height >> nLogyRatioUV_super)), _src_pitch_arr[P],
            (nWidthP >> nLogxRatioUV_super) << pixelsize_super_shift, ((nHeightP - _covered_height) >> nLogyRatioUV_super)
          );
        }
      }
    } // overlap - end

    if (_nlimitc < 255)
    {
      // limit is 0-255 relative, for any bit depth
      float realLimit;
      if (pixelsize_output <= 2)
        realLimit = _nlimitc * (1 << (bits_per_pixel_output - 8));
      else
        realLimit = (float)_nlimitc / 255.0f;
      LimitFunction(_dst_ptr_arr[P], _dst_pitch_arr[P],
        _src_ptr_arr[P], _src_pitch_arr[P],
        nWidthP >> nLogxRatioUV_super, nHeightP >> nLogyRatioUV_super,
        realLimit
      );
    }
  }
}



void	MDegrainN::process_luma_normal_slice(Slicer::TaskData &td)
{
  assert(&td != 0);

  const int rowsize = nBlkSizeY;
  BYTE *pDstCur = _dst_ptr_arr[0] + td._y_beg * rowsize * _dst_pitch_arr[0]; // P.F. why *rowsize? (*nBlkSizeY)
  const BYTE *pSrcCur = _src_ptr_arr[0] + td._y_beg * rowsize * _src_pitch_arr[0]; // P.F. why *rowsize? (*nBlkSizeY)

  for (int by = td._y_beg; by < td._y_end; ++by)
  {
    int xx = 0; // logical offset. Mul by 2 for pixelsize_super==2. Don't mul for indexing int* array
    for (int bx = 0; bx < nBlkXP; ++bx)
    {
      int i = by * nBlkX + bx;
      const BYTE *ref_data_ptr_arr[MAX_TEMP_RAD * 2];
      int pitch_arr[MAX_TEMP_RAD * 2];
      int weight_arr[1 + MAX_TEMP_RAD * 2];

      for (int k = 0; k < _trad * 2; ++k)
      {
        use_block_y(
          ref_data_ptr_arr[k],
          pitch_arr[k],
          weight_arr[k + 1],
          _usable_flag_arr[k],
          _mv_clip_arr[k],
          i,
          _planes_ptr[k][0],
          pSrcCur,
          xx << pixelsize_super_shift,
          _src_pitch_arr[0]
        );
      }

      norm_weights(weight_arr, _trad);

      // luma
      _degrainluma_ptr(
        pDstCur + (xx << pixelsize_output_shift), _dst_pitch_arr[0],
        pSrcCur + (xx << pixelsize_super_shift), _src_pitch_arr[0],
        ref_data_ptr_arr, pitch_arr, weight_arr, _trad
      );

      xx += (nBlkSizeX); // xx: indexing offset

      if (bx == nBlkXP - 1 && _covered_width < nWidthP) // right non-covered region
      {
        if (widen_flag) {
          // the source widened to the output type (8 -> 16 bit, half -> float)
          plane_copy_widen(
            pDstCur + (_covered_width << pixelsize_output_shift), _dst_pitch_arr[0],
            pSrcCur + (_covered_width << pixelsize_super_shift), _src_pitch_arr[0],
            nWidthP - _covered_width, nBlkSizeY
          );
        }
        else {
          // luma
          BitBlt(
            pDstCur + (_covered_width << pixelsize_super_shift), _dst_pitch_arr[0],
            pSrcCur + (_covered_width << pixelsize_super_shift), _src_pitch_arr[0],
            (nWidthP - _covered_width) << pixelsize_super_shift, nBlkSizeY);
        }
      }
    }	// for bx

    pDstCur += rowsize * _dst_pitch_arr[0];
    pSrcCur += rowsize * _src_pitch_arr[0];

    if (by == nBlkYP - 1 && _covered_height < nHeightP) // bottom uncovered region
    {
      // luma
      if (widen_flag) {
        // the source widened to the output type (8 -> 16 bit, half -> float)
        plane_copy_widen(
          pDstCur, _dst_pitch_arr[0],
          pSrcCur, _src_pitch_arr[0],
          nWidthP, nHeightP - _covered_height
        );
      }
      else {
        BitBlt(
          pDstCur, _dst_pitch_arr[0],
          pSrcCur, _src_pitch_arr[0],
          nWidthP << pixelsize_super_shift, nHeightP - _covered_height
        );
      }
    }
  }	// for by
}



void	MDegrainN::process_luma_overlap_slice(Slicer::TaskData &td)
{
  assert(&td != 0);

  if (nOverlapY == 0
    || (td._y_beg == 0 && td._y_end == nBlkYP))
  {
    process_luma_overlap_slice(td._y_beg, td._y_end);
  }

  else
  {
    assert(td._y_end - td._y_beg >= 2);

    process_luma_overlap_slice(td._y_beg, td._y_end - 1);

    const conc::AioAdd <int>	inc_ftor(+1);

    const int cnt_top = conc::AtomicIntOp::exec_new(
      _boundary_cnt_arr[td._y_beg],
      inc_ftor
    );
    if (td._y_beg > 0 && cnt_top == 2)
    {
      process_luma_overlap_slice(td._y_beg - 1, td._y_beg);
    }

    int cnt_bot = 2;
    if (td._y_end < nBlkYP)
    {
      cnt_bot = conc::AtomicIntOp::exec_new(
        _boundary_cnt_arr[td._y_end],
        inc_ftor
      );
    }
    if (cnt_bot == 2)
    {
      process_luma_overlap_slice(td._y_end - 1, td._y_end);
    }
  }
}



void	MDegrainN::process_luma_overlap_slice(int y_beg, int y_end)
{
  TmpBlock       tmp_block;

  const int      rowsize = nBlkSizeY - nOverlapY;
  const BYTE *   pSrcCur = _src_ptr_arr[0] + y_beg * rowsize * _src_pitch_arr[0];

  uint16_t * pDstShort = (_dst_short.empty()) ? 0 : &_dst_short[0] + y_beg * rowsize * _dst_short_pitch;
  int *pDstInt = (_dst_int.empty()) ? 0 : &_dst_int[0] + y_beg * rowsize * _dst_int_pitch;
  const int tmpPitch = nBlkSizeX;
  assert(tmpPitch <= TmpBlock::MAX_SIZE);

  for (int by = y_beg; by < y_end; ++by)
  {
    // indexing overlap windows weighting table: top=0 middle=3 bottom=6
    /*
    0 = Top Left    1 = Top Middle    2 = Top Right
    3 = Middle Left 4 = Middle Middle 5 = Middle Right
    6 = Bottom Left 7 = Bottom Middle 8 = Bottom Right
    */

    int wby = (by == 0) ? 0 * 3 : (by == nBlkYP - 1) ? 2 * 3 : 1 * 3; // 0 for very first, 2*3 for very last, 1*3 for all others in the middle
    int xx = 0; // logical offset. Mul by 2 for pixelsize_super==2. Don't mul for indexing int* array
    for (int bx = 0; bx < nBlkXP; ++bx)
    {
      // select window
      // indexing overlap windows weighting table: left=+0 middle=+1 rightmost=+2
      int wbx = (bx == 0) ? 0 : (bx == nBlkXP - 1) ? 2 : 1; // 0 for very first, 2 for very last, 1 for all others in the middle
      short *winOver = _overwins->GetWindow(wby + wbx);

      int i = by * nBlkX + bx;
      const BYTE *ref_data_ptr_arr[MAX_TEMP_RAD * 2];
      int pitch_arr[MAX_TEMP_RAD * 2];
      int weight_arr[1 + MAX_TEMP_RAD * 2];

      for (int k = 0; k < _trad * 2; ++k)
      {
        use_block_y(
          ref_data_ptr_arr[k],
          pitch_arr[k],
          weight_arr[k + 1],
          _usable_flag_arr[k],
          _mv_clip_arr[k],
          i,
          _planes_ptr[k][0],
          pSrcCur,
          xx << pixelsize_super_shift,
          _src_pitch_arr[0]
        );
      }

      norm_weights(weight_arr, _trad);

      // luma
      _degrainluma_ptr(
        &tmp_block._d[0], tmpPitch << pixelsize_output_shift,
        pSrcCur + (xx << pixelsize_super_shift), _src_pitch_arr[0],
        ref_data_ptr_arr, pitch_arr, weight_arr, _trad
      );
      if (_out16_flag)
      {
        // cast to match the prototype
        _oversluma16_ptr((uint16_t *)(pDstInt + xx), _dst_int_pitch, &tmp_block._d[0], tmpPitch << pixelsize_output_shift, winOver, nBlkSizeX);
      }
      else if (pixelsize_output == 1)
      {
        _oversluma_ptr(
          pDstShort + xx, _dst_short_pitch,
          &tmp_block._d[0], tmpPitch,
          winOver, nBlkSizeX
        );
      }
      else if (pixelsize_output == 2) {
        _oversluma16_ptr((uint16_t *)(pDstInt + xx), _dst_int_pitch, &tmp_block._d[0], tmpPitch << pixelsize_output_shift, winOver, nBlkSizeX);
      }
      else { // pixelsize_output == 4
        _oversluma32_ptr((uint16_t *)(pDstInt + xx), _dst_int_pitch, &tmp_block._d[0], tmpPitch << pixelsize_output_shift, winOver, nBlkSizeX);
      }

      xx += nBlkSizeX - nOverlapX;
    } // for bx

    pSrcCur += rowsize * _src_pitch_arr[0]; // byte pointer
    pDstShort += rowsize * _dst_short_pitch; // short pointer
    pDstInt += rowsize * _dst_int_pitch; // int pointer
  } // for by
}



template <int P>
void	MDegrainN::process_chroma_normal_slice(Slicer::TaskData &td)
{
  assert(&td != 0);
  const int rowsize = nBlkSizeY >> nLogyRatioUV_super; // bad name. it's height really
  BYTE *pDstCur = _dst_ptr_arr[P] + td._y_beg * rowsize * _dst_pitch_arr[P];
  const BYTE *pSrcCur = _src_ptr_arr[P] + td._y_beg * rowsize * _src_pitch_arr[P];

  int effective_nSrcPitch = (nBlkSizeY >> nLogyRatioUV_super) * _src_pitch_arr[P]; // pitch is byte granularity
  int effective_nDstPitch = (nBlkSizeY >> nLogyRatioUV_super) * _dst_pitch_arr[P]; // pitch is short granularity

  for (int by = td._y_beg; by < td._y_end; ++by)
  {
    int xx = 0; // index
    for (int bx = 0; bx < nBlkXP; ++bx)
    {
      int i = by * nBlkX + bx;
      const BYTE *ref_data_ptr_arr[MAX_TEMP_RAD * 2]; // vs: const uint8_t *pointers[radius * 2]; // Moved by the degrain function. 
      int pitch_arr[MAX_TEMP_RAD * 2];
      int weight_arr[1 + MAX_TEMP_RAD * 2]; // 0th is special. vs:int WSrc, WRefs[radius * 2]; 

      for (int k = 0; k < _trad * 2; ++k)
      {
        use_block_uv(
          ref_data_ptr_arr[k],
          pitch_arr[k],
          weight_arr[k + 1],
          _usable_flag_arr[k],
          _mv_clip_arr[k],
          i,
          _planes_ptr[k][P],
          pSrcCur,
          xx << pixelsize_super_shift, // the pointer increment inside knows that xx later here is incremented with nBlkSize and not nBlkSize>>_xRatioUV
              // todo: copy from MDegrainX. Here we shift, and incement with nBlkSize>>_xRatioUV
          _src_pitch_arr[P]
        ); // vs: extra nLogPel, plane, xSubUV, ySubUV, thSAD
      }

      norm_weights(weight_arr, _trad); // normaliseWeights<radius>(WSrc, WRefs);


      // chroma
      _degrainchroma_ptr(
        pDstCur + (xx << pixelsize_output_shift), _dst_pitch_arr[P],
        pSrcCur + (xx << pixelsize_super_shift), _src_pitch_arr[P],
        ref_data_ptr_arr, pitch_arr, weight_arr, _trad
      );

      //if (nLogxRatioUV != nLogxRatioUV_super) // orphaned if. chroma processing failed between 2.7.1-2.7.20
      //xx += nBlkSizeX; // blksize of Y plane, that's why there is xx >> xRatioUVlog above
      xx += (nBlkSizeX >> nLogxRatioUV_super); // xx: indexing offset

      if (bx == nBlkXP - 1 && _covered_width < nWidthP) // right non-covered region
      {
        // chroma
        if (widen_flag) {
          // the source widened to the output type (8 -> 16 bit, half -> float)
          plane_copy_widen(
            pDstCur + ((_covered_width >> nLogxRatioUV_super) << pixelsize_output_shift), _dst_pitch_arr[P],
            pSrcCur + ((_covered_width >> nLogxRatioUV_super) << pixelsize_super_shift), _src_pitch_arr[P],
            (nWidthP - _covered_width) >> nLogxRatioUV_super/* real row_size */, rowsize /* bad name. it's height = nBlkSizeY >> nLogyRatioUV_super*/
          );
        }
        else {
          BitBlt(
            pDstCur + ((_covered_width >> nLogxRatioUV_super) << pixelsize_super_shift), _dst_pitch_arr[P],
            pSrcCur + ((_covered_width >> nLogxRatioUV_super) << pixelsize_super_shift), _src_pitch_arr[P],
            ((nWidthP - _covered_width) >> nLogxRatioUV_super) << pixelsize_super_shift /* real row_size */, rowsize /* bad name. it's height = nBlkSizeY >> nLogyRatioUV_super*/
          );
        }
      }
    } // for bx

    pDstCur += effective_nDstPitch;
    pSrcCur += effective_nSrcPitch;

    if (by == nBlkYP - 1 && _covered_height < nHeightP) // bottom uncovered region
    {
      // chroma
      if (widen_flag) {
        // the source widened to the output type (8 -> 16 bit, half -> float)
        plane_copy_widen(
          pDstCur, _dst_pitch_arr[P],
          pSrcCur, _src_pitch_arr[P],
          nWidthP >> nLogxRatioUV_super, (nHeightP - _covered_height) >> nLogyRatioUV_super /* height */
        );
      }
      else {
        BitBlt(
          pDstCur, _dst_pitch_arr[P],
          pSrcCur, _src_pitch_arr[P],
          (nWidthP >> nLogxRatioUV_super) << pixelsize_super_shift, (nHeightP - _covered_height) >> nLogyRatioUV_super /* height */
        );
      }
    }
  } // for by
}



template <int P>
void	MDegrainN::process_chroma_overlap_slice(Slicer::TaskData &td)
{
  assert(&td != 0);

  if (nOverlapY == 0
    || (td._y_beg == 0 && td._y_end == nBlkYP))
  {
    process_chroma_overlap_slice <P>(td._y_beg, td._y_end);
  }

  else
  {
    assert(td._y_end - td._y_beg >= 2);

    process_chroma_overlap_slice <P>(td._y_beg, td._y_end - 1);

    const conc::AioAdd <int> inc_ftor(+1);

    const int cnt_top = conc::AtomicIntOp::exec_new(
      _boundary_cnt_arr[td._y_beg],
      inc_ftor
    );
    if (td._y_beg > 0 && cnt_top == 2)
    {
      process_chroma_overlap_slice <P>(td._y_beg - 1, td._y_beg);
    }

    int				cnt_bot = 2;
    if (td._y_end < nBlkYP)
    {
      cnt_bot = conc::AtomicIntOp::exec_new(
        _boundary_cnt_arr[td._y_end],
        inc_ftor
      );
    }
    if (cnt_bot == 2)
    {
      process_chroma_overlap_slice <P>(td._y_end - 1, td._y_end);
    }
  }
}



template <int P>
void	MDegrainN::process_chroma_overlap_slice(int y_beg, int y_end)
{
  TmpBlock       tmp_block;

  const int rowsize = (nBlkSizeY - nOverlapY) >> nLogyRatioUV_super; // bad name. it's height really
  const BYTE *pSrcCur = _src_ptr_arr[P] + y_beg * rowsize * _src_pitch_arr[P];

  uint16_t *pDstShort = (_dst_short.empty()) ? 0 : &_dst_short[0] + y_beg * rowsize * _dst_short_pitch;
  int *pDstInt = (_dst_int.empty()) ? 0 : &_dst_int[0] + y_beg * rowsize * _dst_int_pitch;
  const int tmpPitch = nBlkSizeX;
  assert(tmpPitch <= TmpBlock::MAX_SIZE);

  int effective_nSrcPitch = ((nBlkSizeY - nOverlapY) >> nLogyRatioUV_super) * _src_pitch_arr[P]; // pitch is byte granularity
  int effective_dstShortPitch = ((nBlkSizeY - nOverlapY) >> nLogyRatioUV_super) * _dst_short_pitch; // pitch is short granularity
  int effective_dstIntPitch = ((nBlkSizeY - nOverlapY) >> nLogyRatioUV_super) * _dst_int_pitch; // pitch is int granularity

  for (int by = y_beg; by < y_end; ++by)
  {
    // indexing overlap windows weighting table: top=0 middle=3 bottom=6
    /*
    0 = Top Left    1 = Top Middle    2 = Top Right
    3 = Middle Left 4 = Middle Middle 5 = Middle Right
    6 = Bottom Left 7 = Bottom Middle 8 = Bottom Right
    */

    int wby = (by == 0) ? 0 * 3 : (by == nBlkYP - 1) ? 2 * 3 : 1 * 3; // 0 for very first, 2*3 for very last, 1*3 for all others in the middle
    int xx = 0; // logical offset. Mul by 2 for pixelsize_super==2. Don't mul for indexing int* array
    for (int bx = 0; bx < nBlkXP; ++bx)
    {
      // select window
      // indexing overlap windows weighting table: left=+0 middle=+1 rightmost=+2
      int wbx = (bx == 0) ? 0 : (bx == nBlkXP - 1) ? 2 : 1; // 0 for very first, 2 for very last, 1 for all others in the middle
      short *winOverUV = _overwins_uv->GetWindow(wby + wbx);

      int i = by * nBlkX + bx;
      const BYTE *ref_data_ptr_arr[MAX_TEMP_RAD * 2];
      int pitch_arr[MAX_TEMP_RAD * 2];
      int weight_arr[1 + MAX_TEMP_RAD * 2]; // 0th is special

      for (int k = 0; k < _trad * 2; ++k)
      {
        use_block_uv(
          ref_data_ptr_arr[k],
          pitch_arr[k],
          weight_arr[k + 1], // from 1st
          _usable_flag_arr[k],
          _mv_clip_arr[k],
          i,
          _planes_ptr[k][P],
          pSrcCur,
          xx << pixelsize_super_shift, //  the pointer increment inside knows that xx later here is incremented with nBlkSize and not nBlkSize>>_xRatioUV
          _src_pitch_arr[P]
        );
      }

      norm_weights(weight_arr, _trad); // 0th + 1..MAX_TEMP_RAD*2

      // chroma
      // here we don't pass pixelsize, because _degrainchroma_ptr points already to the uint16_t version
      // if the clip was 16 bit one
      _degrainchroma_ptr(
        &tmp_block._d[0], tmpPitch << pixelsize_output_shift,
        pSrcCur + (xx << pixelsize_super_shift), _src_pitch_arr[P],
        ref_data_ptr_arr, pitch_arr, weight_arr, _trad
      );
      if (_out16_flag)
      {
        // cast to match the prototype
        _overschroma16_ptr(
          (uint16_t*)(pDstInt + xx), _dst_int_pitch,
          &tmp_block._d[0], tmpPitch << pixelsize_output_shift,
          winOverUV, nBlkSizeX >> nLogxRatioUV_super);
      }
      else if (pixelsize_output == 1)
      {
        _overschroma_ptr(
          pDstShort + xx, _dst_short_pitch,
          &tmp_block._d[0], tmpPitch,
          winOverUV, nBlkSizeX >> nLogxRatioUV_super);
      } else if (pixelsize_output == 2)
      {
        _overschroma16_ptr(
          (uint16_t*)(pDstInt + xx), _dst_int_pitch, 
          &tmp_block._d[0], tmpPitch << pixelsize_output_shift, 
          winOverUV, nBlkSizeX >> nLogxRatioUV_super);
      }
      else // if (pixelsize_output == 4)
      {
        _overschroma32_ptr(
          (uint16_t*)(pDstInt + xx), _dst_int_pitch,
          &tmp_block._d[0], tmpPitch << pixelsize_output_shift,
          winOverUV, nBlkSizeX >> nLogxRatioUV_super);
      }

      xx += ((nBlkSizeX - nOverlapX) >> nLogxRatioUV_super); // no pixelsize here

    } // for bx

    pSrcCur += effective_nSrcPitch; // pitch is byte granularity
    pDstShort += effective_dstShortPitch; // pitch is short granularity
    pDstInt += effective_dstIntPitch; // pitch is int granularity
  } // for by
}



void	MDegrainN::use_block_y(
  const BYTE * &p, int &np, int &wref, bool usable_flag, const MvClipInfo &c_info,
  int i, const MVPlane *plane_ptr, const BYTE *src_ptr, int xx, int src_pitch
)
{
  if (usable_flag)
  {
    const FakeBlockData &	block = c_info._clip_sptr->GetBlock(0, i);
    const int blx = block.GetX() * nPel + block.GetMV().x;
    const int bly = block.GetY() * nPel + block.GetMV().y;
    p = plane_ptr->GetPointer(blx, bly);
    np = plane_ptr->GetPitch();
    const sad_t block_sad = block.GetSAD(); // SAD of MV Block. Scaled to MVClip's bits_per_pixel;
    wref = DegrainWeight(c_info._thsad, c_info._thsad_sq, block_sad);
  }
  else
  {
    p = src_ptr + xx;
    np = src_pitch;
    wref = 0;
  }
}



void	MDegrainN::use_block_uv(
  const BYTE * &p, int &np, int &wref, bool usable_flag, const MvClipInfo &c_info,
  int i, const MVPlane *plane_ptr, const BYTE *src_ptr, int xx, int src_pitch
)
{
  if (usable_flag)
  {
    const FakeBlockData &block = c_info._clip_sptr->GetBlock(0, i);
    const int blx = pos_to_chroma(block.GetX() * nPel, block.GetMV().x, nLogxRatioUV_super);
    const int bly = pos_to_chroma(block.GetY() * nPel, block.GetMV().y, nLogyRatioUV_super);
    p = plane_ptr->GetPointer(blx, bly);
    np = plane_ptr->GetPitch();
    const sad_t block_sad = block.GetSAD(); // SAD of MV Block. Scaled to MVClip's bits_per_pixel;
    wref = DegrainWeight(c_info._thsadc, c_info._thsadc_sq, block_sad);
  }
  else
  {
    // just to have a valid data pointer, will not count, weight is zero
    p = src_ptr + xx; // done: kill  >> nLogxRatioUV_super from here and put it in the caller like in MDegrainX
    np = src_pitch;
    wref = 0;
  }
}



void MDegrainN::norm_weights(int wref_arr[], int trad)
{
  const int nbr_frames = trad * 2 + 1;

  const int one = 1 << DEGRAIN_WEIGHT_BITS; // 8 bit, 256

  wref_arr[0] = one;
  int wsum = 1;
  for (int k = 0; k < nbr_frames; ++k)
  {
    wsum += wref_arr[k];
  }

  // normalize weights to 256
  int wsrc = one;
  for (int k = 1; k < nbr_frames; ++k)
  {
    const int norm = wref_arr[k] * one / wsum;
    wref_arr[k] = norm;
    wsrc -= norm;
  }
  wref_arr[0] = wsrc;
}

