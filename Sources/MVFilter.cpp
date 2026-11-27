// Author: Manao
// Copyright(c)2006 A.G.Balakhnin aka Fizick - overlap, yRatioUV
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

#include "avisynth.h"

#include "MVClip.h"
#include "MVFilter.h"
#include "commonfunctions.h"



MVFilter::MVFilter(const PClip &vector, const char *filterName, IScriptEnvironment *env, int group_len, int group_ofs,
  bool edge_blocks_supported)
{
  if (vector == 0)
    env->ThrowError("Error in %s : vector clip must be specified", filterName); //v1.8

  MVClip mvClip(vector, 0, 0, env, group_len, group_ofs);

  // Vectors of a block grid reaching beyond the frame edge (MSuper edgepad): a filter not prepared for it would
  // compute the area right of / below the grid (nWidth - nWidth_B) as negative
  if ((mvClip.GetFlags() & MOTION_EDGE_BLOCKS) && !edge_blocks_supported)
    env->ThrowError("%s: vectors of an MSuper with edgepad (blocks beyond the frame edge) are not supported", filterName);

   nWidth = mvClip.GetWidth();
   nHeight = mvClip.GetHeight();
   nHPadding = mvClip.GetHPadding();
   nVPadding = mvClip.GetVPadding();
   nBlkCount = mvClip.GetBlkCount();
   nBlkSizeX = mvClip.GetBlkSizeX();
   nBlkSizeY = mvClip.GetBlkSizeY();
   nBlkX = mvClip.GetBlkX();
   nBlkY = mvClip.GetBlkY();
   nPel = mvClip.GetPel();
   nOverlapX = mvClip.GetOverlapX();
   nOverlapY = mvClip.GetOverlapY();
   pixelType = mvClip.GetPixelType();
   xRatioUV = mvClip.GetXRatioUV(); // PF
   yRatioUV = mvClip.GetYRatioUV();
   chromaSADScale = mvClip.GetChromaSADScale(); // 170504
   nLogxRatioUV = ilog2 (xRatioUV); // SubSampling shift
   nLogyRatioUV = ilog2 (yRatioUV);
   pixelsize = mvClip.GetPixelSize(); // PF
   bits_per_pixel = mvClip.GetBitsPerPixel();
   pixelsize_shift = ilog2(pixelsize);

   name = filterName;
}

void MVFilter::CheckSimilarity(const MVClip &vector, const char *vectorName, IScriptEnvironment *env)
{
   if ( nWidth != vector.GetWidth() )
      env->ThrowError("Error in %s : %s's width is incorrect", name, vectorName); //v1.8
//      env->ThrowError("Error in %s : %s's width is incorrect", name.c_str(), vectorName);

   if ( nHeight != vector.GetHeight() )
      env->ThrowError("Error in %s : %s's height is incorrect", name, vectorName);
//      env->ThrowError("Error in %s : %s's height is incorrect", name.c_str(), vectorName);

   if ( nBlkSizeX != vector.GetBlkSizeX() || nBlkSizeY != vector.GetBlkSizeY())
      env->ThrowError("Error in %s : %s's block size is incorrect", name, vectorName);
//      env->ThrowError("Error in %s : %s's block size is incorrect", name.c_str(), vectorName);

   if ( nPel != vector.GetPel() )
      env->ThrowError("Error in %s : %s's pel precision is incorrect", name, vectorName);
//      env->ThrowError("Error in %s : %s's pel precision is incorrect", name.c_str(), vectorName);

   // the same frame and block size give different block counts with and without edge blocks (MSuper edgepad)
   if ( nBlkX != vector.GetBlkX() || nBlkY != vector.GetBlkY() )
      env->ThrowError("Error in %s : %s's block count is incorrect (vectors of supers with different edgepad?)", name, vectorName);

   if ( nOverlapX != vector.GetOverlapX() ||  nOverlapY != vector.GetOverlapY())
      env->ThrowError("Error in %s : %s's overlap size is incorrect", name, vectorName);
//      env->ThrowError("Error in %s : %s's overlap size is incorrect", name.c_str(), vectorName);

   if ( yRatioUV != vector.GetYRatioUV() )
      env->ThrowError("Error in %s : %s's Y Ratio UV is incorrect", name, vectorName);
//      env->ThrowError("Error in %s : %s's Y Ratio UV is incorrect", name.c_str(), vectorName);
   if ( xRatioUV != vector.GetXRatioUV() )
       env->ThrowError("Error in %s : %s's X Ratio UV is incorrect", name, vectorName);

   if ( pixelsize != vector.GetPixelSize() )
       env->ThrowError("Error in %s : %s's pixel size (bit depth) is incorrect", name, vectorName);

   if ( bits_per_pixel != vector.GetBitsPerPixel() )
     env->ThrowError("Error in %s : %s's bit depth is incorrect", name, vectorName);

}

void MVFilter::CheckDeltaPair(const MVClip &mvbw, const MVClip &mvfw, IScriptEnvironment *env)
{
  if (mvbw.GetDeltaFrame() <= 0 || mvfw.GetDeltaFrame() <= 0)
    env->ThrowError("%s: cannot use motion vectors with absolute frame references.", name);
  // The reference frame is taken from the mvbw delta (n + delta); the forward vectors are read at that frame
  // and must point back to n. With different deltas they would point to another frame: wrong output, no error.
  if (mvbw.GetDeltaFrame() != mvfw.GetDeltaFrame())
    env->ThrowError("%s: mvbw and mvfw must have the same delta (mvbw: %d, mvfw: %d)", name,
      mvbw.GetDeltaFrame(), mvfw.GetDeltaFrame());
}
