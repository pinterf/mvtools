// Make a motion compensate temporal denoiser
// Author: Manao
// Copyright(c)2006 A.G.Balakhnin aka Fizick - YUY2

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

#include "MVSCDetection.h"
#include "ClipFnc.h"
#include "CopyCode.h"
#include "avs/minmax.h"
#include "float16.h"
#include <algorithm>
#include <vector>


MVSCDetection::MVSCDetection(PClip _child, PClip vectors, float Ysc, sad_t nSCD1, int nSCD2, bool isse, IScriptEnvironment* env) :
GenericVideoFilter(_child),
MVFilter(vectors, "MSCDetection", env, 1, 0, true), // edge blocks: counted as any block
mvClip(vectors, nSCD1, nSCD2, env, 1, 0)
{
  has_at_least_v8 = true;
  try { env->CheckVersion(8); }
  catch (const AvisynthError&) { has_at_least_v8 = false; }

  // The mask is written in the output clip's format; the vectors may come from a clip of another bit depth.
  // Ysc: in the output clip's bit depth, 0..1 for float
  clip_pixelsize = vi.ComponentSize();
  clip_float = vi.IsFloatSample(); // older cores: BitsPerComponent() == 32
  if (clip_float) {
    if (Ysc < 0) // default if not provided: -9999
      sceneChangeValue_f = 1.0f;
    else
      sceneChangeValue_f = clamp(Ysc, 0.0f, 1.0f);
  }
  else {
    const int max_value = (1 << vi.BitsPerComponent()) - 1;
    if (Ysc < 0)
      sceneChangeValue = max_value;
    else
      sceneChangeValue = clamp(int(Ysc), 0, max_value);
  }
}

MVSCDetection::~MVSCDetection()
{
}

PVideoFrame __stdcall MVSCDetection::GetFrame(int n, IScriptEnvironment* env)
{
   PVideoFrame dst = env->NewVideoFrame(vi); // no frame props here

  PVideoFrame mvn = mvClip.GetFrame(n, env);
   mvClip.Update(mvn, env);

  // 0 without scene change (0.0 for float), else the scene change value, on every color plane
  const bool sc = !mvClip.IsUsable();
  static const int planes_y[3] = { PLANAR_Y, PLANAR_U, PLANAR_V };
  static const int planes_r[3] = { PLANAR_G, PLANAR_B, PLANAR_R };
  const int *planes = vi.IsRGB() ? planes_r : planes_y;
  const int planecount = !vi.IsPlanar() ? 1 : ClipFnc::is_grey(vi) ? 1 : 3; // packed RGB: one plane
  for (int p = 0; p < planecount; p++) {
    const int plane = vi.IsPlanar() ? planes[p] : 0;
    BYTE *ptr = dst->GetWritePtr(plane);
    const int pitch = dst->GetPitch(plane);
    const int rowsize = dst->GetRowSize(plane);
    const int height = dst->GetHeight(plane);
    if (!sc)
      MemZoneSet(ptr, 0, rowsize, height, 0, 0, pitch);
    else if (clip_pixelsize == 1)
      MemZoneSet(ptr, sceneChangeValue, rowsize, height, 0, 0, pitch);
    else if (clip_pixelsize == 2) {
      const uint16_t v = clip_float ? float_to_half(sceneChangeValue_f) : (uint16_t)sceneChangeValue;
      for (int y = 0; y < height; y++)
        std::fill_n(reinterpret_cast<uint16_t *>(ptr + y * pitch), rowsize / 2, v);
    }
    else
      for (int y = 0; y < height; y++)
        std::fill_n(reinterpret_cast<float *>(ptr + y * pitch), rowsize / 4, sceneChangeValue_f);
  }

  ClipFnc::copy_alpha_from(dst, child, n, vi, env);
  return dst;
}
