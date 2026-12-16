// Show the motion vectors of a clip
// Author: Manao
// Copyright(c)2006 A.G.Balakhnin aka Fizick - YUY2, overlap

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

#include "info.h"
#include "ClipFnc.h"
#include "MVShow.h"
#include	"SuperParams.h"

#include <stdlib.h>
#include <algorithm>
#include <cstdio>
#include <type_traits>
#include "types.h"
//#include <intrin.h>


MVShow::MVShow(PClip _super, PClip vectors, int _scale, int _plane, int _tol, bool _showsad, int _number,
               sad_t nSCD1, int nSCD2, bool _isse, IScriptEnvironment* env) :
GenericVideoFilter(_super),
MVFilter(vectors, "MShow", env, 1, 0, true), // edge blocks: drawn into the padding area, clipped to the frame
mvClip(vectors, nSCD1, nSCD2, env, 1, 0)
{
  has_at_least_v8 = true;
  try { env->CheckVersion(8); }
  catch (const AvisynthError&) { has_at_least_v8 = false; }

  cpuFlags = _isse ? env->GetCPUFlags() : 0;
  nScale = _scale;
  if ( nScale < 1 )
      nScale = 1;

  nPlane = _plane;
  if ( nPlane < 0 )
      nPlane = 0;
   if ( nPlane >= mvClip.GetLevelCount() - 1 )
      nPlane = mvClip.GetLevelCount() - 1;

  nTolerance = _tol;
   if ( nTolerance < 0 )
      nTolerance = 0;

  showSad = _showsad;
  number = _number;

  // get parameters of prepared super clip - v2.0
  const SuperParams params = GetSuperParams(vi);
  int nHeightS = params.nHeight;
  nSuperHPad = params.nHPad;
  nSuperVPad = params.nVPad;
  //int nSuperPel = params.nPel;
  //int nSuperModeYUV = params.nModeYUV;
  //int nSuperLevels = params.nLevels;

  pixelsize_super = vi.ComponentSize();
  bits_per_pixel_super = vi.BitsPerComponent();
  half_flag = vi.IsFloat16();
  if (half_flag) {
    pixelsize_super = sizeof(float);
    bits_per_pixel_super = 32;
    vi_src_work = ClipFnc::float_twin(vi); // the super clip (vi still has its height here)
  }
  nTolerance = nTolerance << (bits_per_pixel - 8); // scale sad tolerance to the SAD of the vectors

  // params.nWidth / nHeight: the real frame size, without the edgepad extension of the super planes
  if (nHeight != nHeightS || nWidth != params.nWidth)
    env->ThrowError("MShow : wrong super frame clip");

  // the level 0 plane with its padding, including the edgepad extension
  vi.height = params.LayoutHeight() + nSuperVPad*2; // one level only (may be redesigned to show all levels with vectors at once)
  // multiple of the vertical chroma subsampling, like the super clip
  vi.height = (vi.height + yRatioUV - 1) / yRatioUV * yRatioUV;
  vi_work = ClipFnc::float_twin(vi);

}

MVShow::~MVShow()
{
}

PVideoFrame __stdcall MVShow::GetFrame(int n, IScriptEnvironment* env)
{
  PVideoFrame	src = child->GetFrame(n, env);
  PVideoFrame	dst = has_at_least_v8 ? env->NewVideoFrameP(vi, &src) : env->NewVideoFrame(vi); // frame property support
  // half: the super frame widened, the float work frame (with the frame properties), rounded at the end
  PVideoFrame dstHalf;
  if (half_flag) {
    src = ClipFnc::widen_half_frame(src, vi_src_work, env, cpuFlags);
    dstHalf = dst;
    dst = has_at_least_v8 ? env->NewVideoFrameP(vi_work, &dstHalf) : env->NewVideoFrame(vi_work);
  }

   BYTE *pDst[3];
     const BYTE *pSrc[3];
    int nDstPitches[3], nSrcPitches[3];

  PVideoFrame mvn = mvClip.GetFrame(n, env);
   mvClip.Update(mvn, env);

       pSrc[0] = YRPLAN(src);
       pSrc[1] = URPLAN(src);
       pSrc[2] = VRPLAN(src);
       nSrcPitches[0] = YPITCH(src);
       nSrcPitches[1] = UPITCH(src);
       nSrcPitches[2] = VPITCH(src);

     pDst[0] = YWPLAN(dst);
       pDst[1] = UWPLAN(dst);
       pDst[2] = VWPLAN(dst);
       nDstPitches[0] = YPITCH(dst);
       nDstPitches[1] = UPITCH(dst);
       nDstPitches[2] = VPITCH(dst);

  // Copy the frame into the created frame
   env->BitBlt(pDst[0], nDstPitches[0], pSrc[0], nSrcPitches[0], vi.width*pixelsize_super, vi.height);
   if (!ClipFnc::is_grey(vi)) {
      env->BitBlt(pDst[1], nDstPitches[1], pSrc[1], nSrcPitches[1], vi.width / xRatioUV * pixelsize_super, vi.height / yRatioUV);
      env->BitBlt(pDst[2], nDstPitches[2], pSrc[2], nSrcPitches[2], vi.width / xRatioUV * pixelsize_super, vi.height / yRatioUV);
    }
  //   if ( !nPlane )

   if ( mvClip.IsUsable() )
      DrawMVs(pDst[0], nDstPitches[0], pSrc[0], nSrcPitches[0]);



  if ( showSad ) {
    char buf[80];
    double mean = 0;
    int nsc = 0;
    sad_t ThSCD1 = mvClip.GetThSCD1();
      for ( int i = 0; i < mvClip.GetBlkCount(); i++ )
    {
         sad_t sad = mvClip.GetBlock(0, i).GetSAD();
//		 DebugPrintf("i= %d, SAD= %d", i, sad);
     mean += sad;
     if (sad > ThSCD1)
            nsc += 1;
    }
    snprintf(buf, sizeof(buf), "%d %d", int(mean / nBlkCount)*8/nBlkSizeX*8/nBlkSizeY, nsc*256/nBlkCount);
    DrawString(dst, half_flag ? vi_work : vi, 0, 0, buf);
  }

  if (number > 0 && number < mvClip.GetBlkCount()) {
    char buf[80];
    FakeBlockData block = mvClip.GetBlock(0, number);
    int x = block.GetX();
    int y = block.GetY();
    snprintf(buf, sizeof(buf), "n=%d x=%d y=%d vx=%d vy=%d sad=%d", number, x, y, block.GetMV().x, block.GetMV().y, block.GetSAD());
    DrawString(dst, half_flag ? vi_work : vi, 0, 0, buf);
    // the block, clipped to the frame (the vector clip may come from a clip with other padding)
    const int x0 = std::max(nSuperHPad + x, 0);
    const int y0 = std::max(nSuperVPad + y, 0);
    const int x1 = std::min(nSuperHPad + x + nBlkSizeX, vi.width);
    const int y1 = std::min(nSuperVPad + y + nBlkSizeY, vi.height);
    if (pixelsize_super == 1)
      DrawBlock<uint8_t>(pDst[0], nDstPitches[0], x0, y0, x1, y1);
    else if (pixelsize_super == 2)
      DrawBlock<uint16_t>(pDst[0], nDstPitches[0], x0, y0, x1, y1);
    else
      DrawBlock<float>(pDst[0], nDstPitches[0], x0, y0, x1, y1);
  }
  if (half_flag) {
    if (has_at_least_v8) env->copyFrameProps(dst, dstHalf);
    ClipFnc::narrow_to_half(dstHalf, dst, vi, cpuFlags);
    dst = dstHalf;
  }
  ClipFnc::fill_alpha_opaque(dst, vi); // the super clip has no meaningful alpha
  return dst;
}

// the selected block in full luma (1.0 for float)
template<typename pixel_t>
void MVShow::DrawBlock(unsigned char *pDst, int nDstPitch, int x0, int y0, int x1, int y1)
{
  const pixel_t luma_max = std::is_floating_point_v<pixel_t> ? pixel_t(1) : pixel_t((1 << bits_per_pixel_super) - 1);
  for (int h = y0; h < y1; h++)
    for (int w = x0; w < x1; w++)
      reinterpret_cast<pixel_t*>(pDst + h * nDstPitch)[w] = luma_max;
}

template<typename pixel_t>
MV_FORCEINLINE void MVShow::DrawPixel(unsigned char *pDst, int nDstPitch, int x, int y, int w, int h, pixel_t luma)
{
  // w, h: frame size. The line can leave the frame: scale > 1, or vectors made with larger padding
  // than the padding of the super clip (e.g. MScaleVect)
  if (( x >= 0 ) && ( x < w ) && ( y >= 0 ) && ( y < h ))
    reinterpret_cast<pixel_t *>(pDst)[x + y * nDstPitch / sizeof(pixel_t)] = luma;
}

// Draw the vector, scaled with the right scalar factor.
void MVShow::DrawMV(unsigned char *pDst, int nDstPitch, int scale,
              int x, int y, int sizex, int sizey, int w, int h, VECTOR vector, int pel)
{
  int x0 =  x; // changed in v1.8, now pDdst is the center of first block
  int y0 =  y;

   bool yLonger = false;
  int incrementVal, endVal;
  int shortLen =  scale*vector.y / pel; // added missed scale - Fizick
  int longLen = scale*vector.x / pel;   //
  if ( abs(shortLen) > abs(longLen)) {
    int swap = shortLen;
    shortLen = longLen;
    longLen = swap;
    yLonger = true;
  }
  endVal = longLen;
  if (longLen < 0) {
    incrementVal = -1;
    longLen = -longLen;
  } else incrementVal = 1;
  int decInc;
  if (longLen==0) decInc=0;
  else decInc = (shortLen << 16) / longLen;
  if (pixelsize_super == 1)
    DrawLine<uint8_t>(pDst, nDstPitch, x0, y0, endVal, incrementVal, decInc, yLonger, w, h);
  else if (pixelsize_super == 2)
    DrawLine<uint16_t>(pDst, nDstPitch, x0, y0, endVal, incrementVal, decInc, yLonger, w, h);
  else
    DrawLine<float>(pDst, nDstPitch, x0, y0, endVal, incrementVal, decInc, yLonger, w, h);
}

// The vector line from the block center: full luma (1.0 for float) fading towards 160 (8 bit scale) at its end
template<typename pixel_t>
void MVShow::DrawLine(unsigned char *pDst, int nDstPitch, int x0, int y0, int endVal, int incrementVal, int decInc,
                      bool yLonger, int w, int h)
{
  constexpr bool is_float = std::is_floating_point_v<pixel_t>;
  using value_t = std::conditional_t<is_float, float, int>;
  const value_t luma_max = is_float ? value_t(1) : value_t((1 << bits_per_pixel_super) - 1);
  const value_t luma160 = is_float ? value_t(160.0f / 255.0f) : value_t(160 << (bits_per_pixel_super - 8));
  int j = 0;
  for (int i = 0; i != endVal; i += incrementVal) {
    const pixel_t luma = pixel_t(luma_max - i * (luma_max - luma160) / endVal);
    if (yLonger)
      DrawPixel<pixel_t>(pDst, nDstPitch, x0 + (j >> 16), y0 + i, w, h, luma);
    else
      DrawPixel<pixel_t>(pDst, nDstPitch, x0 + i, y0 + (j >> 16), w, h, luma);
    j += decInc;
  }
}

void MVShow::DrawMVs(unsigned char *pDst, int nDstPitch, const unsigned char *pSrc,
                     int nSrcPitch)
{
  const FakePlaneOfBlocks &plane = mvClip.GetPlane(nPlane);
  int effectiveScale = plane.GetEffectiveScale();
/* there was some memory access problem, disabled in v1.11
  const unsigned char *s = pSrc;

    if ( nPlane )
    {
      for ( int j = 0; j < plane.GetHeight(); j++)
      {
        for ( int i = 0; i < plane.GetWidth(); i++)
        {
          int val = 0;
          for ( int x = i * effectiveScale ; x < effectiveScale * (i + 1); x++ )
            for ( int y = j * effectiveScale; y < effectiveScale * (j + 1); y++ )
              val += pSrc[x + y * nSrcPitch];
          val = (val + effectiveScale * effectiveScale / 2) / (effectiveScale * effectiveScale);
          for ( int x = i * effectiveScale ; x < effectiveScale * (i + 1); x++ )
            for ( int y = j * effectiveScale; y < effectiveScale * (j + 1); y++ )
              pDst[x + y * nDstPitch] = val;
        }
        s += effectiveScale * nSrcPitch;
      }
    }
*/
  for (int i = 0; i < plane.GetBlockCount(); i++) {
    if (plane[i].GetSAD() < nTolerance) {
      // pDst: top left of the frame, the block positions are relative to the padded area
      // /2: center of the block
      DrawMV(pDst, nDstPitch, nScale * effectiveScale,
        nSuperHPad + plane.GetBlockSizeX() / 2 * effectiveScale + plane[i].GetX() * effectiveScale,
        nSuperVPad + plane.GetBlockSizeY() / 2 * effectiveScale + plane[i].GetY() * effectiveScale,
        (plane.GetBlockSizeX() - plane.GetOverlapX()) * effectiveScale,
        (plane.GetBlockSizeY() - plane.GetOverlapY()) * effectiveScale,
        vi.width, vi.height,
        plane[i].GetMV(), plane.GetPel());
    }
  }
}
