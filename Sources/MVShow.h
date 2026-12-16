// Show the motion vectors of a clip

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

#ifndef __MVSHOW__
#define __MVSHOW__

#include "MVClip.h"
#include "MVFilter.h"

#ifdef _WIN32
#ifndef NOGDI
#define NOGDI
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include "windows.h"
#endif
#include	"avisynth.h"

/*! \brief Filter which show the motion vectors
 */
class MVShow
:	public ::GenericVideoFilter
,	public MVFilter
{
private:
  bool has_at_least_v8;

  MVClip mvClip;

  /*! \brief Scalar factor by which we multiply the motion vectors before drawing them */
  int nScale;

    /*! \brief choose the plane to show */
  int nPlane;

    /*! \brief threshold over which block's mv isn't shown */
  sad_t nTolerance;

    /*! \brief show sad mode : mean sad is shown instead of mvs */
  bool showSad;

  int number;// vector number to show

    int  nSuperHPad;
    int  nSuperVPad;

  // sample size and bit depth of the super clip: the copy and the drawing. MVFilter's pixelsize and
  // bits_per_pixel are the vector clip's (its SAD scale), the vectors may come from a clip of another bit depth.
  int pixelsize_super;
  // 16 bit float (half) super: widened into a float work frame (vi_work), drawn by the float code, rounded to half
  // once; vi_src_work: the float twin of the super clip
  bool half_flag;
  VideoInfo vi_work, vi_src_work;
  int bits_per_pixel_super;

//	inline static double BDABS(double x)
//		{ return ( x < 0 ) ? -x : x; }

  //bool isse;
  int cpuFlags;

public:
  MVShow(PClip _child, PClip vectors, int _scale, int _plane, int _tol, bool _showsad, int number,
          sad_t nSCD1, int nSCD2, bool isse, IScriptEnvironment* env);
  ~MVShow();
  PVideoFrame __stdcall GetFrame(int n, IScriptEnvironment* env) override;

  int __stdcall SetCacheHints(int cachehints, int frame_range) override {
    return cachehints == CACHE_GET_MTMODE ? MT_MULTI_INSTANCE : 0;
  }

  void DrawMVs(unsigned char *pDst, int nDstPitch, const unsigned char *pSrc,
                 int nSrcPitch);
  void DrawMV(unsigned char *pDst, int nDstPitch, int scale,
          int x, int y, int sizex, int sizey, int w, int h, VECTOR vector, int pel);
  template<typename pixel_t>
  void DrawLine(unsigned char *pDst, int nDstPitch, int x0, int y0, int endVal, int incrementVal, int decInc,
                bool yLonger, int w, int h);
  template<typename pixel_t>
  void DrawBlock(unsigned char *pDst, int nDstPitch, int x0, int y0, int x1, int y1);
  template<typename pixel_t>
  void DrawPixel(unsigned char *pDst, int nDstPitch, int x, int y, int w, int h, pixel_t luma);
};

#endif
