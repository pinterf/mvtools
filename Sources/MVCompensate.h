#ifndef __MV_COMPENSATE__
#define __MV_COMPENSATE__

#include	"conc/AtomicInt.h"
#include "CopyCode.h"
#include	"MTSlicer.h"
#include "MVClip.h"
#include "MVFilter.h"
#include "overlap.h"
#include "SharedPtr.h"

#include	<vector>



class MVGroupOfFrames;
class MVPlane;

/*! \brief Filter that compensate the picture
 */
class MVCompensate
:	public GenericVideoFilter
,	public MVFilter
{

public:

  MVCompensate(
    PClip _child, PClip _super, PClip vectors, bool sc, double _recursionPercent,
    sad_t thsad, bool _fields, double _time100, sad_t nSCD1, int nSCD2, bool isse2,
    bool mt_flag, int trad, bool center_flag, PClip cclip_sptr, sad_t thsad2,
    IScriptEnvironment* env_ptr
  );
  ~MVCompensate();
  PVideoFrame __stdcall GetFrame(int n, IScriptEnvironment* env) override;

  int __stdcall SetCacheHints(int cachehints, int frame_range) override {
    // recursion: each frame depends on the previous result, one instance for all threads
    return cachehints == CACHE_GET_MTMODE ? (recursion > 0 ? MT_SERIALIZED : MT_MULTI_INSTANCE) : 0;
  }

private:
  bool has_at_least_v8;

  typedef	SharedPtr <MVClip>	MVClipSPtr;
  class MvClipInfo
  {
  public:
    MVClipSPtr		_clip_sptr;
    sad_t				_thsad;
  };
  typedef	std::vector <MvClipInfo>	MvClipArray;

  typedef	MTSlicer <MVCompensate>	Slicer;

  void           compensate_slice_normal (Slicer::TaskData &td);
  void           compensate_slice_overlap (Slicer::TaskData &td);
  void           compensate_slice_overlap (int y_beg, int y_end);
  bool           compute_src_frame (int &nsrc, int &nvec, int &vindex, int n) const;

  MvClipArray    _mv_clip_arr;
  bool scBehavior;
  int recursion;
  // recursion: pLoop holds the previous result as a padded super (level 0); false until the first frame wrote it
  bool loop_valid;
  bool half_super; // 16 bit float (half) source and super: 2 byte copies, half overlap functions and store
  // 16 bit float (half) with recursion: the super frames widened to float, the float code (pixelsize_super 4, float
  // loop frame) into a float work frame (vi_work), rounded to half once. The loop keeps the unrounded float result.
  bool half_widen;
  VideoInfo vi_work, vi_super_work;
  bool fields;
  PClip super;
  //bool isse_flag;
  int cpuFlags;
  int time256;

  COPYFunction *BLITLUMA;
  COPYFunction *BLITCHROMA;


  OverlapWindows *OverWins;
  OverlapWindows *OverWinsUV;

  OverlapsFunction *OVERSLUMA;
  OverlapsFunction *OVERSCHROMA;
  OverlapsFunction *OVERSLUMA16;
  OverlapsFunction *OVERSCHROMA16;
  OverlapsFunction *OVERSLUMA32;
  OverlapsFunction *OVERSCHROMA32;

  BYTE *DstShort; // holds uint16_t or int or float elements: overlap temp buffer
  BYTE *DstShortU;
  BYTE *DstShortV;
  int dstShortPitch;
  int dstShortPitchUV;

  int nSuperWidth;
  int nSuperHeight;

  // Blocks beyond the frame edge (MOTION_EDGE_BLOCKS, MSuper edgepad). The current-frame blocks come from the super
  // clip, so they read its edge padding. With enough edge padding (edge_ext) the output is written into a frame of
  // the block grid size (vi_dst_ext) and cropped back; else only the blocks inside the frame are processed
  // (nBlkXP x nBlkYP of the nBlkX x nBlkY grid) and the rest is filled as for a frame not covered by whole blocks.
  bool edge_ext;
  int nWidthP, nHeightP;
  int nBlkXP, nBlkYP;
  VideoInfo vi_dst_ext;
  int nSuperHPad;
  int nSuperVPad;
  MVGroupOfFrames *pRefGOF;
  MVGroupOfFrames *pSrcGOF;

  unsigned char *pLoop[3];
  int nLoopPitches[3];

  int            _trad;         // Temporal radius. 0 = single frame
  PClip          _cclip_sptr;   // Frame that will be introduced at the center of the compensated frames.
  bool           _multi_flag;
  bool           _center_flag;  // Indicates if the output frames should be in the order -tr, ..., -1, C, +1, ..., +tr (true) or -1, +1, -2, +2,..., -tr, +tr (false).

  bool           _mt_flag;

  // Processing variables
  MVClip *       _mv_clip_ptr;  // Vector clip used to process this frame
  sad_t            _thsad;
// const int xSubUV; // PF mvfilter has nLogxRatioUV
//	const int		ySubUV;
  int            fieldShift;
  BYTE *         pDst [3];
  int            nDstPitches [3];
  const BYTE *   pSrc[3];
  int            nSrcPitches[3];
  MVPlane *      pPlanes[3];
  MVPlane *      pSrcPlanes[3];

  int pixelsize_super;
  int bits_per_pixel_super;
  int pixelsize_super_shift;
  int ovrBufferElementSize;
  int ovrBufferElementSize_shift;
  int planecount;
  int xRatioUVs[3];
  int yRatioUVs[3];
  int nLogxRatioUVs[3];
  int nLogyRatioUVs[3];

  // This array has an nBlkY size. It is used in vertical overlap mode
  // to avoid read/write sync problems when processing is multithreaded.
  // Only elements corresponding to the first row of each sub-plane are
  // actually used. They count how many sub-planes (excepted their last
  // row) have been processed on each side of the boundary. When a counter
  // reaches 2, the boundary row (just above the element position) can be
  // processed safely.
  std::vector <conc::AtomicInt <int> >
            _boundary_cnt_arr;

};

#endif
