// Create an overlay mask with the motion vectors
// Author: Manao
// Copyright(c)2006 A.G.Balakhnin aka Fizick - YUY2, occlusion
// See legal notice in Copying.txt for more information
//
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

#include "ClipFnc.h"
#include "CopyCode.h"
#include "MaskFun.h"
#include "MVClip.h"
#include "MVFilter.h"
#include "MVMask.h"
#include <algorithm>
#include "PlaneExtend.h"

#include <cmath>
#include <vector>
//#include <intrin.h>



MVMask::MVMask(
  PClip _child, PClip vectors, double ml, double gm, int _kind, double _time100, int Ysc,
  sad_t nSCD1, int nSCD2, bool _isse, IScriptEnvironment* env
)
  : GenericVideoFilter(_child)
  , MVFilter(vectors, "MMask", env, 1, 0, true) // edge blocks: the mask is upsized to the block grid size and cropped
  , mvClip(vectors, nSCD1, nSCD2, env, 1, 0)
{
  has_at_least_v8 = true;
  try { env->CheckVersion(8); }
  catch (const AvisynthError&) { has_at_least_v8 = false; }

  cpuFlags = _isse ? env->GetCPUFlags() : 0;

  fMaskNormFactor = 1.0f / ml; // Fizick
  fMaskNormFactor2 = fMaskNormFactor*fMaskNormFactor;
  
  // base: YY12 luma+chroma 8x8 -> 2, proportionally bigger with ((1<<bits_per_pixel)-8) and (nBlkSizeX*nBlkSizeY)
  // The SAD scale of the format (bit depth, block size, chroma part; 2.7.17.22 correction for YV16/YV24), taken from
  // the scaling of a fixed 8x8 8 bit reference SAD. 2.7.17.22-2.7.49 it was the scaled thSCD1 / thSCD1, which
  // depends on thSCD1: thSCD1 > 16320 is clamped before the scaling (e.g. 99999 to switch off the scene change
  // detection made the mask about 4x stronger), thSCD1=0 gave 0 / 0.
  constexpr sad_t sadRef = 8 * 8 * 255;
  fSADMaskNormFactor = (double)mvClip.ScaleSADFrom8x8(sadRef) / sadRef / 3 * 8*8 * 2;

//	nLengthMax = pow((double(ml),gm);

  fGamma = gm;
  if (gm < 0)
    fGamma = 1;
  fHalfGamma = fGamma*0.5f;

  kind = _kind; // inplace of showsad
  if (kind < 0 || kind > 5)
    env->ThrowError("MMask: kind must be 0 to 5");

  if (_time100 < 0 || _time100 > 100)
    env->ThrowError("MMask: time must be 0.0 to 100.0");
  time256 = int(256 * _time100 / 100);

  chroma = !ClipFnc::is_grey(vi); // 2.7.19.22-
  // target format is independent from the vector clip's original format
  maskclip_bits_per_pixel = vi.BitsPerComponent();
  maskclip_pixelsize = vi.ComponentSize();
  half_flag = vi.IsFloat16();
  if (half_flag) {
    maskclip_bits_per_pixel = 32;
    maskclip_pixelsize = sizeof(float);
    vi_work = ClipFnc::float_twin(vi);
  }

  if (kind == 5 && !chroma)
    env->ThrowError("MMask: input clip cannot be greyscale for kind=5");

  if (!vi.IsPlanar() )
    env->ThrowError("MMask: input clip must be planar or YUY2");

  nSceneChangeValue = (Ysc < 0) ? 0 : ((Ysc > 255) ? 255 : Ysc); // for 8 bit masks
  // 10-16 bit: full scale, as the mask itself (StretchMask: 255 -> max_pixel_value)
  nSceneChangeValue16 = (uint16_t)StretchMask(nSceneChangeValue, StretchMaskMul(maskclip_bits_per_pixel));

  smallMask = new unsigned char[nBlkX * nBlkY];
  smallMaskV = new unsigned char[nBlkX * nBlkY];

  maskclip_nWidth = vi.width;
  maskclip_nHeight = vi.height;

  nWidthB = nBlkX*(nBlkSizeX - nOverlapX) + nOverlapX;
  nHeightB = nBlkY*(nBlkSizeY - nOverlapY) + nOverlapY;

  // Edge blocks (MSuper edgepad): the block grid reaches beyond the frame; the mask is upsized onto a frame of the
  // block grid size (vi_ext) and cropped, so that the blocks keep their position.
  edge_ext = (mvClip.GetFlags() & MOTION_EDGE_BLOCKS) && (maskclip_nWidth < nWidthB || maskclip_nHeight < nHeightB);
  if (!edge_ext && maskclip_nWidth < nWidthB)
    env->ThrowError("MMask: input clip width is too small");
  if (!edge_ext && maskclip_nHeight < nHeightB)
    env->ThrowError("MMask: input clip height is too small");
  vi_ext = half_flag ? vi_work : vi;
  vi_ext.width = std::max(maskclip_nWidth, nWidthB);
  vi_ext.height = std::max(maskclip_nHeight, nHeightB);

  if (chroma) {
    if (vi.IsPlanar() && vi.IsRGB()) {
      nHeightUV = maskclip_nHeight;
      nWidthUV = maskclip_nWidth;
      nHeightBUV = nHeightB;
      nWidthBUV = nWidthB;
    } else {
      int maskclip_xLogRatioUV = vi.GetPlaneWidthSubsampling(PLANAR_U);
      int maskclip_yLogRatioUV = vi.GetPlaneHeightSubsampling(PLANAR_U);
      if ((nWidthB % (1 << maskclip_xLogRatioUV) != 0) || (nHeightB % (1 << maskclip_yLogRatioUV) != 0))
        env->ThrowError("MMask: input clip width or height is not appropriate for subsampling");

      nHeightUV = maskclip_nHeight >> maskclip_yLogRatioUV; // the output (input clip) size, as the luma and the width
      nWidthUV = maskclip_nWidth >> maskclip_xLogRatioUV;
      nHeightBUV = nHeightB >> maskclip_yLogRatioUV;
      nWidthBUV = nWidthB >> maskclip_xLogRatioUV;
    }
  }

  /*
  if (xRatioUV != (1 << vi.GetPlaneWidthSubsampling(PLANAR_U)) || yRatioUV != (1 << vi.GetPlaneHeightSubsampling(PLANAR_U)) || 
      bits_per_pixel != vi.BitsPerComponent())
  {
    env->ThrowError("MMask: input clip format has different bit depth or subsampling");
  }
  */


 // old upsizer replaced by Fizick
  upsizer = new SimpleResize(nWidthB, nHeightB, nBlkX, nBlkY, cpuFlags);
  if(chroma)
    upsizerUV = new SimpleResize(nWidthBUV, nHeightBUV, nBlkX, nBlkY, cpuFlags);



}


MVMask::~MVMask()
{
  delete[] smallMask;
  delete[] smallMaskV;
  delete upsizer;
  if (chroma)
    delete upsizerUV;
}

unsigned char MVMask::Length(VECTOR v, unsigned char pel)
{
  double norme = double(v.x * v.x + v.y * v.y) / (pel * pel);

//	double l = 255 * pow(norme,nGamma) / nLengthMax;
  double l = 255 * pow(norme*fMaskNormFactor2, fHalfGamma); //Fizick - simply rewritten

  return (unsigned char)((l > 255) ? 255 : l);
}

// 8 bit mask value -> 32 bit float pixel: v/255 in every plane, a mask is 0..1 in the U/V planes as well (it has
// no chroma meaning there; kind=3..5 have their zero vector at 0.5, as at 128 for 8 bit).
static inline float mask_to_float(int v)
{
  return v * (1.0f / 255.0f); // as ConvertBits(32, fulls=true): x * (1/255)
}

// 32 bit float output of one mask plane. The mask is built as the 8 bit one (the same upsizer, then the columns
// right of the block grid width wB and the rows below the grid height hB repeat the last ones) in t, then
// converted to float. t: max(w, wB) * max(h, hB) bytes. A plain pointer, not the std::vector: with a vector
// reference the compiler cannot rule out that the float stores change the vector's data pointer (aliasing).
static void upsize_mask_plane_float(SimpleResize* upsizer, const unsigned char* smallMask, int nBlkX,
  BYTE* pDst, int nDstPitch, int wB, int hB, int w, int h, uint8_t* t)
{
  // edge blocks (edge_ext): the target frame has the block grid size, bigger than the clip
  w = std::max(w, wB);
  h = std::max(h, hB);
  upsizer->SimpleResizeDo_uint8(t, wB, hB, w, smallMask, nBlkX, nBlkX);
  for (int y = 0; y < hB; y++)
    for (int x = wB; x < w; x++)
      t[y * w + x] = t[y * w + wB - 1];
  for (int y = hB; y < h; y++)
    std::copy(t + (hB - 1) * w, t + hB * w, t + y * w);
  for (int y = 0; y < h; y++) {
    float* d = reinterpret_cast<float*>(pDst + y * nDstPitch);
    for (int x = 0; x < w; x++)
      d[x] = mask_to_float(t[y * w + x]);
  }
}

// Fills a 32 bit float plane with an 8 bit mask value (scene change).
static void fill_mask_plane_float(BYTE* pDst, int nDstPitch, int w, int h, int v)
{
  const float f = mask_to_float(v);
  for (int y = 0; y < h; y++)
    std::fill_n(reinterpret_cast<float*>(pDst + y * nDstPitch), w, f);
}

/*
unsigned char MVMask::SAD(unsigned int s)
{
//	double l = 255 * pow(s, nGamma) / nLengthMax);
  double l = 255 * pow((s*4*fMaskNormFactor)/(nBlkSizeX*nBlkSizeY), fGamma); // Fizick - now linear for gm=1
  return (unsigned char)((l > 255) ? 255 : l);
}
*/
PVideoFrame __stdcall MVMask::GetFrame(int n, IScriptEnvironment* env)
{
  const bool needSrcFrame = (kind == 5); // at other types input only provides format
  PVideoFrame src;
  if (needSrcFrame)
    src = child->GetFrame(n, env);
  PVideoFrame dst = has_at_least_v8 && needSrcFrame ? env->NewVideoFrameP(vi, &src) : env->NewVideoFrame(vi); // frame property support
  // half: the source widened, the float work frame (with the frame properties), rounded at the end
  PVideoFrame dstHalf;
  if (half_flag) {
    if (needSrcFrame)
      src = ClipFnc::widen_half_frame(src, vi_work, env, cpuFlags);
    dstHalf = dst;
    dst = has_at_least_v8 ? env->NewVideoFrameP(vi_work, &dstHalf) : env->NewVideoFrame(vi_work);
  }
  // edge_ext: the mask is written onto a frame of the block grid size, cropped into dst at the end.
  // A reference, not a copy: a second PVideoFrame of dst would make it non-writable.
  PVideoFrame dstExt;
  if (edge_ext)
    dstExt = env->NewVideoFrame(vi_ext);
  const PVideoFrame& target = edge_ext ? dstExt : dst;
  const BYTE *pSrc[3];
  BYTE *pDst[3];
  int nDstPitches[3];
  int nSrcPitches[3];

  const bool isRGB = vi.IsRGB(); // only planar rgb

  if (needSrcFrame) {
    if (isRGB) {
      pSrc[0] = GRPLAN(src);
      pSrc[1] = BRPLAN(src);
      pSrc[2] = RRPLAN(src);
      nSrcPitches[0] = GPITCH(src);
      nSrcPitches[1] = BPITCH(src);
      nSrcPitches[2] = RPITCH(src);
    }
    else {
      pSrc[0] = YRPLAN(src);
      nSrcPitches[0] = YPITCH(src);
      if (chroma) {
        pSrc[1] = URPLAN(src);
        pSrc[2] = VRPLAN(src);
        nSrcPitches[1] = UPITCH(src);
        nSrcPitches[2] = VPITCH(src);
      }
    }
  }
  if (isRGB) {
    pDst[0] = GWPLAN(target);
    pDst[1] = BWPLAN(target);
    pDst[2] = RWPLAN(target);
    nDstPitches[0] = GPITCH(target);
    nDstPitches[1] = BPITCH(target);
    nDstPitches[2] = RPITCH(target);
  }
  else {
    pDst[0] = YWPLAN(target);
    nDstPitches[0] = YPITCH(target);
    if (chroma) {
      pDst[1] = UWPLAN(target);
      pDst[2] = VWPLAN(target);
      nDstPitches[1] = UPITCH(target);
      nDstPitches[2] = VPITCH(target);
    }
  }

  PVideoFrame mvn = mvClip.GetFrame(n, env);
  mvClip.Update(mvn, env);

  // 8 bit work plane of the 32 bit float output, luma size (the biggest plane; edge_ext: the block grid size)
  std::vector<uint8_t> tmpMask;
  if (maskclip_pixelsize == 4)
    tmpMask.resize((size_t)std::max(maskclip_nWidth, nWidthB) * std::max(maskclip_nHeight, nHeightB));

  if (mvClip.IsUsable())
  {
    // smallMask is 8 bits, this is the target
    if (kind == 0) // vector length mask
    {
      for (int j = 0; j < nBlkCount; j++)
        smallMask[j] = Length(mvClip.GetBlock(0, j).GetMV(), mvClip.GetPel());
    }
    else if (kind == 1) // SAD mask
    {
      //for ( int j = 0; j < nBlkCount; j++)
      //	smallMask[j] = SAD(mvClip.GetBlock(0, j).GetSAD()); 
      double factor_corrected = 4.0*fMaskNormFactor / fSADMaskNormFactor; // normalize for other format's (4:2:2/4:4:4) bigger luma part and/or chroma=false. Base: YV12's luma+chroma SAD
      // and yes, here is the original maskclip base bits_per_pixel
      double factor_old = 4.0*fMaskNormFactor / (nBlkSizeX*nBlkSizeY) / (1 << (bits_per_pixel - 8)); // kept for reference. factor_corrected is the same for old YV12 (compatibility)

      MakeSADMaskTime(mvClip, nBlkX, nBlkY, factor_corrected, fGamma, nPel, smallMask, nBlkX, time256, nBlkSizeX - nOverlapX, nBlkSizeY - nOverlapY);
//      MakeSADMaskTime(mvClip, nBlkX, nBlkY, factor_old, fGamma, nPel, smallMask, nBlkX, time256, nBlkSizeX - nOverlapX, nBlkSizeY - nOverlapY);
    }
    else if (kind == 2) // occlusion mask
    {
      //MakeVectorOcclusionMaskTime(mvClip, nBlkX, nBlkY, fMaskNormFactor, fGamma, nPel, smallMask, nBlkX, 256, nBlkSizeX - nOverlapX, nBlkSizeY - nOverlapY) ;
      MakeVectorOcclusionMaskTime(mvClip, nBlkX, nBlkY, 1.0 / fMaskNormFactor, fGamma, nPel, smallMask, nBlkX, time256, nBlkSizeX - nOverlapX, nBlkSizeY - nOverlapY);
    }
    else if (kind == 3) // vector x mask
    {
      for (int j = 0; j < nBlkCount; j++)
        smallMask[j] = std::max(int(0), std::min(255, int(mvClip.GetBlock(0, j).GetMV().x * fMaskNormFactor * 100 + 128))); // shited by 128 for signed support
      //smallMask[j] = mvClip.GetBlock(0, j).GetMV().x + 128; // shited by 128 for signed support
    }
    else if (kind == 4) // vector y mask
    {
      for (int j = 0; j < nBlkCount; j++)
        smallMask[j] = std::max(int(0), std::min(255, int(mvClip.GetBlock(0, j).GetMV().y * fMaskNormFactor * 100 + 128))); // shited by 128 for signed support
      //smallMask[j] = mvClip.GetBlock(0, j).GetMV().y + 128; // shited by 128 for signed support
    }
    else if (kind == 5) // vector x mask in U, y mask in V
    {
      for (int j = 0; j < nBlkCount; j++) {
        VECTOR v = mvClip.GetBlock(0, j).GetMV();
      //smallMask[j] = v.x + 128; // shited by 128 for signed support
      //smallMaskV[j] = v.y + 128; // shited by 128 for signed support
        smallMask[j] = std::max(0, std::min(255, int(v.x * fMaskNormFactor * 100 + 128))); // shifted by 128 for signed support
        smallMaskV[j] = std::max(0, std::min(255, int(v.y * fMaskNormFactor * 100 + 128))); // shifted by 128 for signed support
      }
    }

    if (kind == 5) { // do not change luma for kind=5
      env->BitBlt(pDst[0], nDstPitches[0], pSrc[0], nSrcPitches[0], maskclip_nWidth*maskclip_pixelsize, maskclip_nHeight);
    }
    else {
      // different upsizers to scale smallMask from 8 bit-only to bits_per_pixel
      if (maskclip_pixelsize == 1) {
        upsizer->SimpleResizeDo_uint8(pDst[0], nWidthB, nHeightB, nDstPitches[0], smallMask, nBlkX, nBlkX);
        if (maskclip_nWidth > nWidthB) // fill right
          for (int h = 0; h < maskclip_nHeight; h++)
            for (int w = nWidthB; w < maskclip_nWidth; w++)
              *(pDst[0] + h*nDstPitches[0] + w) = *(pDst[0] + h*nDstPitches[0] + (nWidthB - 1));
      }
      else if (maskclip_pixelsize == 2) {
        // 8 bit source, 10-16 bit target
        upsizer->SimpleResizeDo_uint8_to_uint16(pDst[0], nWidthB, nHeightB, nDstPitches[0], smallMask, nBlkX, nBlkX, maskclip_bits_per_pixel);
        if (maskclip_nWidth > nWidthB) // fill right
          for (int h = 0; h < maskclip_nHeight; h++)
            for (int w = nWidthB; w < maskclip_nWidth; w++)
              *(uint16_t *)(pDst[0] + h*nDstPitches[0] + w*maskclip_pixelsize) = *(uint16_t *)(pDst[0] + h*nDstPitches[0] + (nWidthB - 1) * maskclip_pixelsize);
      }
      else {
        // 32 bit float: fills the whole plane (right and bottom included)
        upsize_mask_plane_float(upsizer, smallMask, nBlkX, pDst[0], nDstPitches[0], nWidthB, nHeightB,
          maskclip_nWidth, maskclip_nHeight, tmpMask.data());
      }
      if (maskclip_pixelsize != 4) {
        for (int y = nHeightB; y < maskclip_nHeight; y++)
          env->BitBlt(pDst[0] + y*nDstPitches[0], nDstPitches[0], pDst[0] + (nHeightB - 1)*nDstPitches[0], nDstPitches[0], maskclip_nWidth*maskclip_pixelsize, 1);
      }
      // replicate last valid bottom line. pre 2.7.19.22: possible garbage
      //env->BitBlt(pDst[0] + nHeightB*nDstPitches[0], nDstPitches[0], pDst[0] + (nHeightB - 1)*nDstPitches[0], nDstPitches[0], nWidth*pixelsize, nHeight - nHeightB);
    }

    if (chroma) {
      if (maskclip_pixelsize == 1) {
        // chroma
        upsizerUV->SimpleResizeDo_uint8(pDst[1], nWidthBUV, nHeightBUV, nDstPitches[1], smallMask, nBlkX, nBlkX);

        if (kind == 5)
          upsizerUV->SimpleResizeDo_uint8(pDst[2], nWidthBUV, nHeightBUV, nDstPitches[2], smallMaskV, nBlkX, nBlkX);
        else
          upsizerUV->SimpleResizeDo_uint8(pDst[2], nWidthBUV, nHeightBUV, nDstPitches[2], smallMask, nBlkX, nBlkX);
        if (nWidthUV > nWidthBUV) // fill right
          for (int h = 0; h < nHeightUV; h++)
            for (int w = nWidthBUV; w < nWidthUV; w++)
            {
              *(pDst[1] + h*nDstPitches[1] + w) = *(pDst[1] + h*nDstPitches[1] + nWidthBUV - 1);
              *(pDst[2] + h*nDstPitches[2] + w) = *(pDst[2] + h*nDstPitches[2] + nWidthBUV - 1);
            }
      }
      else if (maskclip_pixelsize == 4) {
        // 32 bit float, the whole planes (right and bottom included)
        upsize_mask_plane_float(upsizerUV, smallMask, nBlkX, pDst[1], nDstPitches[1], nWidthBUV, nHeightBUV,
          nWidthUV, nHeightUV, tmpMask.data());
        upsize_mask_plane_float(upsizerUV, kind == 5 ? smallMaskV : smallMask, nBlkX, pDst[2], nDstPitches[2],
          nWidthBUV, nHeightBUV, nWidthUV, nHeightUV, tmpMask.data());
      }
      else {
        // chroma
        upsizerUV->SimpleResizeDo_uint8_to_uint16(pDst[1], nWidthBUV, nHeightBUV, nDstPitches[1], smallMask, nBlkX, nBlkX, maskclip_bits_per_pixel);

        if (kind == 5)
          upsizerUV->SimpleResizeDo_uint8_to_uint16(pDst[2], nWidthBUV, nHeightBUV, nDstPitches[2], smallMaskV, nBlkX, nBlkX, maskclip_bits_per_pixel);
        else
          upsizerUV->SimpleResizeDo_uint8_to_uint16(pDst[2], nWidthBUV, nHeightBUV, nDstPitches[2], smallMask, nBlkX, nBlkX, maskclip_bits_per_pixel);
        if (nWidthUV > nWidthBUV) // fill right
          for (int h = 0; h < nHeightUV; h++)
            for (int w = nWidthBUV; w < nWidthUV; w++)
            {
              *(uint16_t *)(pDst[1] + h*nDstPitches[1] + w*maskclip_pixelsize) = *(uint16_t *)(pDst[1] + h*nDstPitches[1] + (nWidthBUV - 1)*maskclip_pixelsize);
              *(uint16_t *)(pDst[2] + h*nDstPitches[2] + w*maskclip_pixelsize) = *(uint16_t *)(pDst[2] + h*nDstPitches[2] + (nWidthBUV - 1)*maskclip_pixelsize);
            }
      }
      if (maskclip_pixelsize != 4) {
        for (int y = nHeightBUV; y < nHeightUV; y++)
        {
          env->BitBlt(pDst[1] + y*nDstPitches[1], nDstPitches[1], pDst[1] + (nHeightBUV - 1)*nDstPitches[1], nDstPitches[1], nWidthUV*maskclip_pixelsize, 1);
          env->BitBlt(pDst[2] + y*nDstPitches[2], nDstPitches[2], pDst[2] + (nHeightBUV - 1)*nDstPitches[2], nDstPitches[2], nWidthUV*maskclip_pixelsize, 1);
        }
      }
    }
    // replicate last valid bottom line. pre 2.7.19.22: possible garbage
    //if (nHeightUV > nHeightBUV)
    // {
    //  env->BitBlt(pDst[1] + nHeightBUV*nDstPitches[1], nDstPitches[1], pDst[1] + (nHeightBUV - 1)*nDstPitches[1], nDstPitches[1], nWidthUV*pixelsize, nHeightUV - nHeightBUV);
    //  env->BitBlt(pDst[2] + nHeightBUV*nDstPitches[2], nDstPitches[2], pDst[2] + (nHeightBUV - 1)*nDstPitches[2], nDstPitches[2], nWidthUV*pixelsize, nHeightUV - nHeightBUV);
    // }
  }
  else {
    if (kind == 5)
      env->BitBlt(pDst[0], nDstPitches[0], pSrc[0], nSrcPitches[0], maskclip_nWidth*maskclip_pixelsize, maskclip_nHeight); // copy luma
    else {
      if(maskclip_pixelsize == 1)
        MemZoneSet(pDst[0], nSceneChangeValue, maskclip_nWidth, maskclip_nHeight, 0, 0, nDstPitches[0]);
      else if(maskclip_pixelsize == 2)
        MemZoneSet16((uint16_t *)pDst[0], nSceneChangeValue16, maskclip_nWidth, maskclip_nHeight, 0, 0, nDstPitches[0]);
      else
        fill_mask_plane_float(pDst[0], nDstPitches[0], maskclip_nWidth, maskclip_nHeight, nSceneChangeValue);
    }
    if (chroma) {
      if (maskclip_pixelsize == 1) {
        MemZoneSet(pDst[1], nSceneChangeValue, nWidthUV, nHeightUV, 0, 0, nDstPitches[1]);
        MemZoneSet(pDst[2], nSceneChangeValue, nWidthUV, nHeightUV, 0, 0, nDstPitches[2]);
      }
      else if (maskclip_pixelsize == 4) {
        fill_mask_plane_float(pDst[1], nDstPitches[1], nWidthUV, nHeightUV, nSceneChangeValue);
        fill_mask_plane_float(pDst[2], nDstPitches[2], nWidthUV, nHeightUV, nSceneChangeValue);
      }
      else {
        MemZoneSet16((uint16_t *)pDst[1], nSceneChangeValue16, nWidthUV, nHeightUV, 0, 0, nDstPitches[1]);
        MemZoneSet16((uint16_t *)pDst[2], nSceneChangeValue16, nWidthUV, nHeightUV, 0, 0, nDstPitches[2]);
      }
    }
  }


  if (edge_ext)
  {
    const int log_x = (chroma && !isRGB) ? vi.GetPlaneWidthSubsampling(PLANAR_U) : 0;
    const int log_y = (chroma && !isRGB) ? vi.GetPlaneHeightSubsampling(PLANAR_U) : 0;
    crop_frame_into(dst, dstExt, maskclip_nWidth, maskclip_nHeight, chroma ? 3 : 1, log_x, log_y, maskclip_pixelsize, env);
  }

  if (half_flag) {
    if (has_at_least_v8) env->copyFrameProps(dst, dstHalf);
    ClipFnc::narrow_to_half(dstHalf, dst, vi, cpuFlags);
    dst = dstHalf;
  }
  ClipFnc::copy_alpha_from(dst, child, n, vi, env);
  return dst;
}
