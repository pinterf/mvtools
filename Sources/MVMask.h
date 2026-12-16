// Create an overlay mask with the motion vectors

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

#ifndef __MV_MASK__
#define __MV_MASK__

#include "MVClip.h"
#include "MVFilter.h"
#include "SimpleResize.h"


/*! \brief Filter which shows the motion mask
 */
class MVMask
  : public GenericVideoFilter
  , public MVFilter {
private:
  bool has_at_least_v8;

  MVClip mvClip;

  double fHalfGamma;
  double fGamma;
  double fMaskNormFactor;
  double fMaskNormFactor2;
  double fSADMaskNormFactor; // 2.7.17.22
// bool showsad;
  int kind; // new param instead of showsad - Fizick
  int time256;
  unsigned char nSceneChangeValue;
  uint16_t nSceneChangeValue16;

  // unsigned char *LUTBilinear;
  unsigned char *smallMask;
  unsigned char *smallMaskV;

  // Upsizer *upsizer; // old slow bugged resizer replaced by fast SimpleResize (Fizick)
  SimpleResize *upsizer;
  SimpleResize *upsizerUV;

  int nWidthB;
  int nHeightB;
  int nWidthBUV;
  int nHeightBUV;

  int nWidthUV;
  int nHeightUV;

  // bool isInitialized;

  // void ComputeLUTBilinear();
  unsigned char Length(VECTOR v, unsigned char pel);
  // unsigned char SAD(unsigned int); PF uncomm
  // void EnlargeMaskBilinear(unsigned char *derp, const int pitch);
  // void Reorganize(unsigned char *d, int dp);

  //bool isse;
  int cpuFlags;

  bool chroma;
  int maskclip_bits_per_pixel;
  int maskclip_pixelsize;
  // 16 bit float (half) clip: the float code (maskclip_pixelsize 4) writes a float work frame (vi_work), rounded to
  // half once; kind=5 reads the source widened
  bool half_flag;
  VideoInfo vi_work;
  int maskclip_nWidth;
  int maskclip_nHeight;

  bool edge_ext; // the block grid reaches beyond the frame (edge blocks, MSuper edgepad): mask on a vi_ext frame
  VideoInfo vi_ext;

public:
  MVMask(::PClip _child, ::PClip mvs, double _maxlength, double _gamma, int _kind, double _time100,
    int _scvalue, sad_t nSCD1, int nSCD2, bool isse, ::IScriptEnvironment* env);
  ~MVMask();
  ::PVideoFrame __stdcall GetFrame(int n, IScriptEnvironment* env) override;

  int __stdcall SetCacheHints(int cachehints, int frame_range) override {
    return cachehints == CACHE_GET_MTMODE ? MT_MULTI_INSTANCE : 0;
  }

};

#endif
