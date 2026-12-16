/*****************************************************************************

        ClipFnc.h
        Author: Laurent de Soras, 2011

Various utility functions related to avisynth clips.

*Tab=3***********************************************************************/



#if ! defined (ClipFnc_HEADER_INCLUDED)
#define	ClipFnc_HEADER_INCLUDED

#if defined (_MSC_VER)
  #pragma once
  #pragma warning (4 : 4250)
#endif



/*\\\ INCLUDE FILES \\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\*/

#include "types.h"


/*! \brief Macros for accessing easily frame pointers & pitch */
#define YRPLAN(a) ((a)->GetReadPtr(PLANAR_Y))
#define YWPLAN(a) ((a)->GetWritePtr(PLANAR_Y))
#define URPLAN(a) ((a)->GetReadPtr(PLANAR_U))
#define UWPLAN(a) ((a)->GetWritePtr(PLANAR_U))
#define VRPLAN(a) ((a)->GetReadPtr(PLANAR_V))
#define VWPLAN(a) ((a)->GetWritePtr(PLANAR_V))
#define YPITCH(a) ((a)->GetPitch(PLANAR_Y))
#define UPITCH(a) ((a)->GetPitch(PLANAR_U))
#define VPITCH(a) ((a)->GetPitch(PLANAR_V))

// PF 161204 Planar RGB access
#define GRPLAN(a) ((a)->GetReadPtr(PLANAR_G))
#define GWPLAN(a) ((a)->GetWritePtr(PLANAR_G))
#define BRPLAN(a) ((a)->GetReadPtr(PLANAR_B))
#define BWPLAN(a) ((a)->GetWritePtr(PLANAR_B))
#define RRPLAN(a) ((a)->GetReadPtr(PLANAR_R))
#define RWPLAN(a) ((a)->GetWritePtr(PLANAR_R))
#define GPITCH(a) ((a)->GetPitch(PLANAR_G))
#define BPITCH(a) ((a)->GetPitch(PLANAR_B))
#define RPITCH(a) ((a)->GetPitch(PLANAR_R))



// avisynth.h forward declarations
class IScriptEnvironment;
class PClip;
class PVideoFrame;
struct VideoInfo;



class ClipFnc
{

/*\\\ PUBLIC \\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\*/

public:

  static int		compute_fieldshift (::PClip &clp, bool field_flag, int npel, int nsrc, int nref);
  static void		format_vector_clip (::VideoInfo &vi, bool single_line_flag, int nbr_blk_x, const char *vccs_0, int size_bytes, const char *funcname_0, IScriptEnvironment *env);
  static int		compute_mvclip_best_width (int nbr_blk_x, int unit_size, int align);
  static sad_t		interpolate_thsad (sad_t thsad1, sad_t thsad2, int d, int tr);

  // Color format helpers (2.7.48), also for the formats added in Avisynth+ interface V13
  // (YA, 410, 440, 411 in all bit depths). Greyscale means Y or YA: no U/V planes.
  static bool		is_ya (const ::VideoInfo &vi);        // Y + alpha (4:0:0:A)
  static bool		is_grey (const ::VideoInfo &vi);      // Y or YA: no U/V planes
  static bool		is_yuv_any (const ::VideoInfo &vi);   // YUV or YUVA (incl. YUY2, YA)
  static bool		has_alpha (const ::VideoInfo &vi);    // planar YUVA, YA or planar RGBA
  static int		nbr_planes_processed (const ::VideoInfo &vi); // color planes processed by mvtools (alpha is not)
  // copies the alpha plane of src to dst when the format has alpha; no-op otherwise
  static void		copy_alpha (::PVideoFrame &dst, const ::PVideoFrame &src, const ::VideoInfo &vi, IScriptEnvironment *env);
  // sets the alpha plane fully opaque (max value, 1.0 for float) when the format has alpha
  static void		fill_alpha_opaque (::PVideoFrame &dst, const ::VideoInfo &vi);
  // same, the alpha source is frame n of clip; the frame is fetched only for formats with alpha
  static void		copy_alpha_from (::PVideoFrame &dst, ::PClip &clip, int n, const ::VideoInfo &vi, IScriptEnvironment *env);
  // 16 bit float (half) clips processed by the 32 bit float code (FLOAT16_PLAN.md):
  // the float twin of a format (same layout, 32 bit float samples)
  static ::VideoInfo	float_twin (const ::VideoInfo &vi);
  // the color planes (not alpha) of a half frame widened into a new frame of vi_float, the float twin of its clip
  static ::PVideoFrame	widen_half_frame (const ::PVideoFrame &src, const ::VideoInfo &vi_float, IScriptEnvironment *env, int cpuFlags);
  // the color planes of a float work frame rounded into the half frame dst of format vi
  static void		narrow_to_half (::PVideoFrame &dst, const ::PVideoFrame &src_float, const ::VideoInfo &vi, int cpuFlags);
  // the host knows the 10-16 bit and float formats (Avisynth+); classic Avisynth 2.6 is 8 bit only
  static bool		host_has_high_bit_depth (IScriptEnvironment *env);



/*\\\ PROTECTED \\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\*/

protected:



/*\\\ PRIVATE \\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\*/

private:



/*\\\ FORBIDDEN MEMBER FUNCTIONS \\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\*/

private:

            ClipFnc ();
            ClipFnc (const ClipFnc &other);
  virtual			~ClipFnc () {}
  ClipFnc &		operator = (const ClipFnc &other);
  bool				operator == (const ClipFnc &other) const;
  bool				operator != (const ClipFnc &other) const;

};	// class ClipFnc



//#include	"ClipFnc.hpp"



#endif	// ClipFnc_HEADER_INCLUDED



/*\\\ EOF \\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\*/
