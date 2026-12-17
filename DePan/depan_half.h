// 16 bit float (half, Avisynth+ interface V15) frames for DePan and DePanEstimate.
// The filters process half clips as 32 bit float: the frame is widened to a float copy, processed with the
// 32 bit float code, and the result is rounded to half once at the end. So the result of a half clip is the
// 32 bit float result of the same clip converted to half.
// Used by both plugins (DePanEstimate includes it from the DePan folder). Scalar conversion (float16.h of
// mvtools, the same bits as F16C / NEON): DePan processes one frame per output frame, the conversion is a
// small part of the time.

// This program is free software; you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation.

#ifndef __DEPAN_HALF_H__
#define __DEPAN_HALF_H__

#include "avisynth.h"
#include "../Sources/float16.h"
#include <stdint.h>

// the same format with 32 bit float samples
static inline VideoInfo depan_float_twin(const VideoInfo &vi)
{
  VideoInfo vf = vi;
  vf.pixel_type = (vi.pixel_type & ~VideoInfo::CS_Sample_Bits_Mask) | VideoInfo::CS_Sample_Bits_32;
  return vf;
}

// all planes of a planar frame: Y, U, V or G, B, R, then alpha; Y and YA: no U, V
static inline int depan_all_planes(const VideoInfo &vi, int planes[4])
{
  int n = 0;
  if (vi.IsRGB()) {
    planes[n++] = PLANAR_G; planes[n++] = PLANAR_B; planes[n++] = PLANAR_R;
  }
  else {
    planes[n++] = PLANAR_Y;
    if (!vi.IsY() && !vi.IsYA()) {
      planes[n++] = PLANAR_U; planes[n++] = PLANAR_V;
    }
  }
  if (vi.IsYUVA() || vi.IsPlanarRGBA())
    planes[n++] = PLANAR_A;
  return n;
}

// half frame -> new 32 bit float frame (vi_float: depan_float_twin of the half clip), all planes
static inline PVideoFrame depan_widen_half_frame(const PVideoFrame &src, const VideoInfo &vi_float, IScriptEnvironment *env)
{
  PVideoFrame dst = env->NewVideoFrame(vi_float);
  int planes[4];
  const int n = depan_all_planes(vi_float, planes);
  for (int p = 0; p < n; p++) {
    const int plane = planes[p];
    const uint8_t *srcp = src->GetReadPtr(plane);
    uint8_t *dstp = dst->GetWritePtr(plane);
    const int width = src->GetRowSize(plane) / (int)sizeof(uint16_t);
    for (int y = 0; y < src->GetHeight(plane); y++) {
      const uint16_t *s = reinterpret_cast<const uint16_t *>(srcp);
      float *d = reinterpret_cast<float *>(dstp);
      for (int x = 0; x < width; x++)
        d[x] = half_to_float(s[x]);
      srcp += src->GetPitch(plane);
      dstp += dst->GetPitch(plane);
    }
  }
  return dst;
}

// 32 bit float frame -> the half frame dst (vi: the half clip), all planes, rounded once (to nearest even)
static inline void depan_narrow_to_half(PVideoFrame &dst, const PVideoFrame &src_float, const VideoInfo &vi)
{
  int planes[4];
  const int n = depan_all_planes(vi, planes);
  for (int p = 0; p < n; p++) {
    const int plane = planes[p];
    const uint8_t *srcp = src_float->GetReadPtr(plane);
    uint8_t *dstp = dst->GetWritePtr(plane);
    const int width = dst->GetRowSize(plane) / (int)sizeof(uint16_t);
    for (int y = 0; y < dst->GetHeight(plane); y++) {
      const float *s = reinterpret_cast<const float *>(srcp);
      uint16_t *d = reinterpret_cast<uint16_t *>(dstp);
      for (int x = 0; x < width; x++)
        d[x] = float_to_half(s[x]);
      srcp += src_float->GetPitch(plane);
      dstp += dst->GetPitch(plane);
    }
  }
}

#endif
