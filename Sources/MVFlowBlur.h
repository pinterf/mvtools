#ifndef __MV_FLOWBLUR__
#define __MV_FLOWBLUR__

#include "MVClip.h"
#include "MVFilter.h"
#include "SimpleResize.h"

class MVFlowBlur
:	public GenericVideoFilter
,	public MVFilter
{
private:
   bool has_at_least_v8;

   MVClip mvClipB;
   MVClip mvClipF;
   int blur256; // blur time interval
   int prec; // blur precision (pixels)
   PClip finest;
   //bool isse;
   int cpuFlags;

//    bool usePelClipHere;

  // fullframe vector mask
   short *VXFullYB; //backward
   short *VXFullUVB;
   short *VYFullYB;
   short *VYFullUVB;
   short *VXFullYF;
   short *VXFullUVF;
   short *VYFullYF;
   short *VYFullUVF;

   // Small vector mask
   short *VXSmallYB;
   short *VXSmallUVB;
   short *VYSmallYB;
   short *VYSmallUVB;
   short *VXSmallYF;
   short *VXSmallUVF;
   short *VYSmallYF;
   short *VYSmallUVF;

   int nWidthUV;
   int nHeightUV;
   int VPitchY, VPitchUV;
   // block grid padded to cover the whole frame and its size: the size of the small / upsized vector fields,
   // see the constructor
   int nBlkXP, nBlkYP;
   int nWidthP, nHeightP, nWidthPUV, nHeightPUV;

   int nHPaddingUV;
   int nVPaddingUV;

   SimpleResize *upsizer;
   SimpleResize *upsizerUV;

   bool is444;
   bool isGrey;
   bool isRGB; // avs+ planar
   //bool needDistinctChroma; buffer usage not yet optimized like in MFlowFPS

   int pixelsize_super;
   // 16 bit float (half): processed by the float code (pixelsize_super 4) from widened input frames into a float
   // work frame (vi_work), rounded to half once; vi_in_work: the float twin of the frames read (finest)
   bool half_flag;
   VideoInfo vi_work, vi_in_work;
   int bits_per_pixel_super;
   int pixelsize_super_shift;
   int planecount;
   int xRatioUVs[3];
   int yRatioUVs[3];
   int nLogxRatioUVs[3];
   int nLogyRatioUVs[3];

   template<typename pixel_t, int nLOGPEL>
   void FlowBlur(BYTE * pdst, int dst_pitch, const BYTE *prefB, int ref_pitch,
     short *VXFullB, short *VXFullF, short *VYFullB, short *VYFullF,
     int VPitch, int width, int height, int time256, int nb);


public:
  MVFlowBlur(PClip _child, PClip _finest, PClip _mvbw, PClip _mvfw, int _blur256, int _prec,
                int nSCD1, int nSCD2, bool isse, IScriptEnvironment* env);
  ~MVFlowBlur();
  PVideoFrame __stdcall GetFrame(int n, IScriptEnvironment* env) override;

  int __stdcall SetCacheHints(int cachehints, int frame_range) override {
    return cachehints == CACHE_GET_MTMODE ? MT_MULTI_INSTANCE : 0;
  }

};

#endif
