// MFlowFps, MFlowInter: the flow interpolation kernels, the C / SIMD dispatch (moved here from MaskFun.cpp)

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

// A file of its own: the C kernels (MaskFun.hpp) are instantiated here and must be compiled without fused
// multiply-add (CMake: -ffp-contract=off for this file and MaskFun_neon.cpp; GCC and Clang with
// -ffp-contract=fast would contract the float blends, and "#pragma clang fp contract(off)" is ignored under fast).
// The C, the x86 SIMD and the NEON kernels then give the same results on x86 and aarch64.

#include "MaskFun.h"

// C, AVX2 or AVX-512 BASE, NEON (8 / 16 bit; the same results). The kernels: MaskFun.hpp (C), MaskFun_avx2.cpp,
// MaskFun_avx512b.cpp (dispatched on the CPUF_AVX512_BASE group flag), MaskFun_neon.cpp
#define FLOW_ARGS pdst, dst_pitch, prefB, prefF, ref_pitch, VXFullB, VXFullF, VYFullB, VYFullF, MaskB, MaskF, VPitch, width, height, time256
#define FLOW_PARAMS uint8_t * pdst, int dst_pitch, const uint8_t *prefB, const uint8_t *prefF, int ref_pitch,   short *VXFullB, short *VXFullF, short *VYFullB, short *VYFullF, uint8_t *MaskB, uint8_t *MaskF, int VPitch, int width, int height, int time256
template<typename pixel_t, int NPELL2>
static void FlowInterSimple_Sel(int cpuFlags, FLOW_PARAMS)
{
#ifdef INTEL_INTRINSICS
  if constexpr (sizeof(pixel_t) <= 2) {
#ifdef INTEL_INTRINSICS_AVX512
    if ((cpuFlags & CPUF_AVX512_BASE) == CPUF_AVX512_BASE) { FlowInterSimple_avx512b<pixel_t, NPELL2>(FLOW_ARGS); return; }
#endif
    if (cpuFlags & CPUF_AVX2) { FlowInterSimple_avx2<pixel_t, NPELL2>(FLOW_ARGS); return; }
  }
#endif
#ifdef NEON_INTRINSICS
  if constexpr (sizeof(pixel_t) <= 2) {
    if (cpuFlags & CPUF_ARM_NEON) { FlowInterSimple_neon<pixel_t, NPELL2>(FLOW_ARGS); return; }
  }
#endif
  FlowInterSimple_NPel<pixel_t, NPELL2>(FLOW_ARGS);
}
template<typename pixel_t, int NPELL2>
static void FlowInter_Sel(int cpuFlags, FLOW_PARAMS)
{
#ifdef INTEL_INTRINSICS
  if constexpr (sizeof(pixel_t) <= 2) {
#ifdef INTEL_INTRINSICS_AVX512
    if ((cpuFlags & CPUF_AVX512_BASE) == CPUF_AVX512_BASE) { FlowInter_avx512b<pixel_t, NPELL2>(FLOW_ARGS); return; }
#endif
    if (cpuFlags & CPUF_AVX2) { FlowInter_avx2<pixel_t, NPELL2>(FLOW_ARGS); return; }
  }
#endif
#ifdef NEON_INTRINSICS
  if constexpr (sizeof(pixel_t) <= 2) {
    if (cpuFlags & CPUF_ARM_NEON) { FlowInter_neon<pixel_t, NPELL2>(FLOW_ARGS); return; }
  }
#endif
  FlowInter_NPel<pixel_t, NPELL2>(FLOW_ARGS);
}
template<typename pixel_t, int NPELL2>
static void FlowInterExtra_Sel(int cpuFlags, FLOW_PARAMS, short *VXFullBB, short *VXFullFF, short *VYFullBB, short *VYFullFF)
{
#ifdef INTEL_INTRINSICS
  if constexpr (sizeof(pixel_t) <= 2) {
#ifdef INTEL_INTRINSICS_AVX512
    if ((cpuFlags & CPUF_AVX512_BASE) == CPUF_AVX512_BASE) { FlowInterExtra_avx512b<pixel_t, NPELL2>(FLOW_ARGS, VXFullBB, VXFullFF, VYFullBB, VYFullFF); return; }
#endif
    if (cpuFlags & CPUF_AVX2) { FlowInterExtra_avx2<pixel_t, NPELL2>(FLOW_ARGS, VXFullBB, VXFullFF, VYFullBB, VYFullFF); return; }
  }
#endif
#ifdef NEON_INTRINSICS
  if constexpr (sizeof(pixel_t) <= 2) {
    if (cpuFlags & CPUF_ARM_NEON) { FlowInterExtra_neon<pixel_t, NPELL2>(FLOW_ARGS, VXFullBB, VXFullFF, VYFullBB, VYFullFF); return; }
  }
#endif
  FlowInterExtra_NPel<pixel_t, NPELL2>(FLOW_ARGS, VXFullBB, VXFullFF, VYFullBB, VYFullFF);
}
#undef FLOW_ARGS
#undef FLOW_PARAMS

template<typename pixel_t>
void FlowInter(
  uint8_t * pdst, int dst_pitch, const uint8_t *prefB, const uint8_t *prefF, int ref_pitch,
  short *VXFullB, short *VXFullF, short *VYFullB, short *VYFullF, uint8_t *MaskB, uint8_t *MaskF,
  int VPitch, int width, int height, int time256, int nPel, int cpuFlags)
{
  if (nPel == 1)
  {
    FlowInter_Sel<pixel_t, 0>(cpuFlags,
      pdst, dst_pitch, prefB, prefF, ref_pitch,
      VXFullB, VXFullF, VYFullB, VYFullF, MaskB, MaskF,
      VPitch, width, height, time256
      );
  }
  else if (nPel == 2)
  {
    FlowInter_Sel<pixel_t, 1>(cpuFlags,
      pdst, dst_pitch, prefB, prefF, ref_pitch,
      VXFullB, VXFullF, VYFullB, VYFullF, MaskB, MaskF,
      VPitch, width, height, time256
      );
  }
  else if (nPel == 4)
  {
    FlowInter_Sel<pixel_t, 2>(cpuFlags,
      pdst, dst_pitch, prefB, prefF, ref_pitch,
      VXFullB, VXFullF, VYFullB, VYFullF, MaskB, MaskF,
      VPitch, width, height, time256
      );
  }
}

template<typename pixel_t>
void FlowInterExtra(
  uint8_t * pdst, int dst_pitch, const uint8_t *prefB, const uint8_t *prefF, int ref_pitch,
  short *VXFullB, short *VXFullF, short *VYFullB, short *VYFullF, uint8_t *MaskB, uint8_t *MaskF,
  int VPitch, int width, int height, int time256, int nPel,
  short *VXFullBB, short *VXFullFF, short *VYFullBB, short *VYFullFF, int cpuFlags)
{
  if (nPel == 1)
  {
    FlowInterExtra_Sel<pixel_t, 0>(cpuFlags,
      pdst, dst_pitch, prefB, prefF, ref_pitch,
      VXFullB, VXFullF, VYFullB, VYFullF, MaskB, MaskF,
      VPitch, width, height, time256,
      VXFullBB, VXFullFF, VYFullBB, VYFullFF
      );
  }
  else if (nPel == 2)
  {
    FlowInterExtra_Sel<pixel_t, 1>(cpuFlags,
      pdst, dst_pitch, prefB, prefF, ref_pitch,
      VXFullB, VXFullF, VYFullB, VYFullF, MaskB, MaskF,
      VPitch, width, height, time256,
      VXFullBB, VXFullFF, VYFullBB, VYFullFF
      );
  }
  else if (nPel == 4)
  {
    FlowInterExtra_Sel<pixel_t, 2>(cpuFlags,
      pdst, dst_pitch, prefB, prefF, ref_pitch,
      VXFullB, VXFullF, VYFullB, VYFullF, MaskB, MaskF,
      VPitch, width, height, time256,
      VXFullBB, VXFullFF, VYFullBB, VYFullFF
      );
  }
}

template<typename pixel_t>
void FlowInterSimple(
  uint8_t * pdst, int dst_pitch, const uint8_t *prefB, const uint8_t *prefF, int ref_pitch,
  short *VXFullB, short *VXFullF, short *VYFullB, short *VYFullF, uint8_t *MaskB, uint8_t *MaskF,
  int VPitch, int width, int height, int time256, int nPel, int cpuFlags)
{
  if (nPel == 1)
  {
    // every pixel with its own vector (up to 2.7.49 pel=1 had a paired version: the odd pixel was fetched with the
    // even pixel's vector, 2-3 % of the pixels differed at the edges of the moving areas)
    FlowInterSimple_Sel<pixel_t, 0>(cpuFlags,
      pdst, dst_pitch, prefB, prefF, ref_pitch,
      VXFullB, VXFullF, VYFullB, VYFullF, MaskB, MaskF,
      VPitch, width, height, time256
      );
  }
  else if (nPel == 2)
  {
    FlowInterSimple_Sel<pixel_t, 1>(cpuFlags,
      pdst, dst_pitch, prefB, prefF, ref_pitch,
      VXFullB, VXFullF, VYFullB, VYFullF, MaskB, MaskF,
      VPitch, width, height, time256
      );
  }
  else if (nPel == 4)
  {
    FlowInterSimple_Sel<pixel_t, 2>(cpuFlags,
      pdst, dst_pitch, prefB, prefF, ref_pitch,
      VXFullB, VXFullF, VYFullB, VYFullF, MaskB, MaskF,
      VPitch, width, height, time256
      );
  }
}

// instantiate
template void FlowInterSimple<uint8_t>(uint8_t * pdst, int dst_pitch, const uint8_t *prefB, const uint8_t *prefF, int ref_pitch,
  short *VXFullB, short *VXFullF, short *VYFullB, short *VYFullF, uint8_t *MaskB, uint8_t *MaskF,
  int VPitch, int width, int height, int time256, int nPel, int cpuFlags);
template void FlowInterSimple<uint16_t>(uint8_t * pdst, int dst_pitch, const uint8_t *prefB, const uint8_t *prefF, int ref_pitch,
  short *VXFullB, short *VXFullF, short *VYFullB, short *VYFullF, uint8_t *MaskB, uint8_t *MaskF,
  int VPitch, int width, int height, int time256, int nPel, int cpuFlags);
template void FlowInterSimple<float>(uint8_t * pdst, int dst_pitch, const uint8_t *prefB, const uint8_t *prefF, int ref_pitch,
  short *VXFullB, short *VXFullF, short *VYFullB, short *VYFullF, uint8_t *MaskB, uint8_t *MaskF,
  int VPitch, int width, int height, int time256, int nPel, int cpuFlags);

template void FlowInter<uint8_t>(uint8_t * pdst, int dst_pitch, const uint8_t *prefB, const uint8_t *prefF, int ref_pitch,
  short *VXFullB, short *VXFullF, short *VYFullB, short *VYFullF, uint8_t *MaskB, uint8_t *MaskF,
  int VPitch, int width, int height, int time256, int nPel, int cpuFlags);
template void FlowInter<uint16_t>(uint8_t * pdst, int dst_pitch, const uint8_t *prefB, const uint8_t *prefF, int ref_pitch,
  short *VXFullB, short *VXFullF, short *VYFullB, short *VYFullF, uint8_t *MaskB, uint8_t *MaskF,
  int VPitch, int width, int height, int time256, int nPel, int cpuFlags);
template void FlowInter<float>(uint8_t * pdst, int dst_pitch, const uint8_t *prefB, const uint8_t *prefF, int ref_pitch,
  short *VXFullB, short *VXFullF, short *VYFullB, short *VYFullF, uint8_t *MaskB, uint8_t *MaskF,
  int VPitch, int width, int height, int time256, int nPel, int cpuFlags);

template void FlowInterExtra<uint8_t>(uint8_t * pdst, int dst_pitch, const uint8_t *prefB, const uint8_t *prefF, int ref_pitch,
  short *VXFullB, short *VXFullF, short *VYFullB, short *VYFullF, uint8_t *MaskB, uint8_t *MaskF,
  int VPitch, int width, int height, int time256, int nPel,
  short *VXFullBB, short *VXFullFF, short *VYFullBB, short *VYFullFF, int cpuFlags);
template void FlowInterExtra<uint16_t>(uint8_t * pdst, int dst_pitch, const uint8_t *prefB, const uint8_t *prefF, int ref_pitch,
  short *VXFullB, short *VXFullF, short *VYFullB, short *VYFullF, uint8_t *MaskB, uint8_t *MaskF,
  int VPitch, int width, int height, int time256, int nPel,
  short *VXFullBB, short *VXFullFF, short *VYFullBB, short *VYFullFF, int cpuFlags);
template void FlowInterExtra<float>(uint8_t * pdst, int dst_pitch, const uint8_t *prefB, const uint8_t *prefF, int ref_pitch,
  short *VXFullB, short *VXFullF, short *VYFullB, short *VYFullF, uint8_t *MaskB, uint8_t *MaskF,
  int VPitch, int width, int height, int time256, int nPel,
  short *VXFullBB, short *VXFullFF, short *VYFullBB, short *VYFullFF, int cpuFlags);


