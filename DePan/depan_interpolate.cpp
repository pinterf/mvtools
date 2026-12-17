/*
  DePan plugin for Avisynth 2.6 interface - global motion estimation and compensation of camera pan
  Version 1.9, November 5, 2006.
  Version 1.10.0, April 29, 2007
  Version 1.10.1
  Version 1.13.1, April 6, 2016
  Version 2.13.1, November 19, 2016 by pinterf
  (tranformation internal functions)
  Copyright(c)2004-2016, A.G. Balakhnin aka Fizick
  bag@hotmail.ru

  10-16 bit depth support for Avisynth+ by pinterf

  This program is free software; you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation.

  This program is distributed in the hope that it will be useful,
  but WITHOUT ANY WARRANTY; without even the implied warranty of
  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
  GNU General Public License for more details.

  You should have received a copy of the GNU General Public License
  along with this program; if not, write to the Free Software
  Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.

*/

#include "avisynth.h"
#include <stdint.h>
#include <cmath>
#include <algorithm>

#include "depan.h"

// Sample arithmetic of the compensation: int for 8-16 bit, float for 32 bit float.
// 32 bit float: the same coefficient tables as the integer path (the same positions, weights / 32 or / 2048),
// computed in float without rounding and without clamping to a range (float samples have no fixed range).
// 16 bit float (half) is not processed here: the callers widen it to 32 bit float.
template<typename pixel_t> struct depan_acc { using type = int; };
template<> struct depan_acc<float> { using type = float; };

// weighted sum scaled by 2^shift -> sample value. integer: rounded; float: exact scaling
template<typename pixel_t, typename T>
static inline typename depan_acc<pixel_t>::type descale(T sum, int shift)
{
  if constexpr (std::is_floating_point<pixel_t>::value)
    return (float)sum * (1.0f / (float)(1 << shift));
  else
    return (int)((sum + ((T)1 << (shift - 1))) >> shift);
}

// float interpolation result -> sample value. integer: rounded (positive values); float: as is
template<typename pixel_t>
static inline typename depan_acc<pixel_t>::type round_f(float x)
{
  if constexpr (std::is_floating_point<pixel_t>::value)
    return x;
  else
    return (int)(x + 0.5f);
}

// integer: limited to 0..pixel_max; float: not limited
template<typename pixel_t, typename T>
static inline pixel_t limit_px(T x, int pixel_max)
{
  if constexpr (std::is_floating_point<pixel_t>::value)
    return (pixel_t)x;
  else
    return (pixel_t)std::max(std::min((int)x, pixel_max), 0);
}

// average of two samples. integer: rounded; float: exact
template<typename pixel_t>
static inline pixel_t avg2(pixel_t a, pixel_t b)
{
  if constexpr (std::is_floating_point<pixel_t>::value)
    return (a + b) * 0.5f;
  else
    return (pixel_t)((a + b + 1) / 2);
}

/* moved to depan.h
#define MIRROR_TOP 1
#define MIRROR_BOTTOM 2
#define MIRROR_LEFT 4
#define MIRROR_RIGHT 8
*/

template <typename pixel_t>
void compensate_plane_nearest2(uint8_t *dstp8, int dst_pitch, const uint8_t * srcp8, int src_pitch, int row_size, int height, transform tr, int mirror, float border, int blurmax, int bits_per_pixel)
{
  const pixel_t border_px = border >= 0 ? (pixel_t)border : (pixel_t)0; // used only when border >= 0
  dst_pitch /= sizeof(pixel_t);
  src_pitch /= sizeof(pixel_t);  // src_pitch = src->GetRowSize(plane) in bytes
  row_size /= sizeof(pixel_t);   // src_width = src->GetRowSize(plane) in bytes

  pixel_t *dstp = reinterpret_cast<pixel_t *>(dstp8);
  const pixel_t *srcp = reinterpret_cast<const pixel_t *>(srcp8);

  // if border >=0, then we fill empty edge (border) pixels by that value
  // work1row_size is work array, it must have size >= 1*row_size

  // if mirror > 0, than we fill empty edge (border) pixels by mirrored (reflected) pixels from border,
  // according to bit set of "mirror" parameter:                   (added in v.0.9)
  // mirror = 1 - only top
  // mirror = 2 - only bottom
  // mirror = 4 - only left
  // mirror = 8 - only right
  // any combination - sum of above

  int h, row;
  int rowleft, hlow;
  float xsrc, ysrc;
  int w0;
  int inttr0;
  int *rowleftwork = new int[row_size];

  typename depan_acc<pixel_t>::type smoothed;
  int blurlen;
  int i;

  // for mirror

  int mtop = mirror & MIRROR_TOP;
  int mbottom = mirror & MIRROR_BOTTOM;
  int mleft = mirror & MIRROR_LEFT;
  int mright = mirror & MIRROR_RIGHT;

  // select if rotation, zoom?

  if (tr.dxy == 0 && tr.dyx == 0 && tr.dxx == 1 && tr.dyy == 1) { // only translation - fast

    for (h = 0; h < height; h++) {

      ysrc = tr.dyc + h;
      hlow = (int)floor(ysrc + 0.5f);

      inttr0 = (int)floor(tr.dxc + 0.5f);
      rowleft = inttr0;
      // xsrc = tr[0];
      // rowleft = (int)floor(xsrc);  // low

      if (hlow < 0 && mtop) hlow = -hlow;  // mirror borders
      if (hlow >= height && mbottom) hlow = height + height - hlow - 2;

      w0 = hlow*src_pitch;
      if ((hlow >= 0) && (hlow < height)) {  // middle lines

        for (row = 0; row < row_size; row++) {
          rowleft = inttr0 + row;

          // xsrc = tr[0]+row;            // hided simle formulas,
          // rowleft = (int)floor(xsrc);  // but slow

          //  x,y point is in square: (rowleft,hlow) to (rowleft+1,hlow+1)

          if ((rowleft >= 0) && (rowleft < row_size)) {
            dstp[row] = srcp[w0 + rowleft];
          }
          else if (rowleft < 0 && mleft) {
            if (blurmax > 0) {
              blurlen = std::min(blurmax, -rowleft);
              smoothed = 0;
              for (i = -rowleft - blurlen + 1; i <= -rowleft; i++)
                smoothed += srcp[w0 + i];
              dstp[row] = smoothed / blurlen;   // v. 1.3
            }
            else { // no blur
              dstp[row] = srcp[w0 - rowleft];    // not very precise - may be bicubic?
            }
          }
          else if (rowleft >= row_size && mright) {
            if (blurmax > 0) {
              blurlen = std::min(blurmax, rowleft - row_size + 1);
              smoothed = 0;
              for (i = row_size + row_size - rowleft - 2; i < row_size + row_size - rowleft - 2 + blurlen; i++)
                smoothed += srcp[w0 + i];
              dstp[row] = smoothed / blurlen;  // v. 1.3
            }
            else {// no blur
              dstp[row] = srcp[w0 + row_size + row_size - rowleft - 2];   // not very precise - may be bicubic?
            }
          }
          else if (border >= 0) {   // if shifted point is out of frame, fill using border value
            dstp[row] = border_px;
          }


        } // end for
      }
      else if (border >= 0) { // out lines
        for (row = 0; row < row_size; row++) {
          dstp[row] = border_px;
        }
      }

      dstp += dst_pitch; // next line
    }
  }
  //-----------------------------------------------------------------------------
  else if (tr.dxy == 0 && tr.dyx == 0) { 
    // no rotation, only zoom and translation  - fast

    // prepare positions   (they are not dependent from h) for fast processing
    for (row = 0; row < row_size; row++) {
      xsrc = tr.dxc + tr.dxx*row;
      rowleftwork[row] = (int)floor(xsrc + 0.5f);
      rowleft = rowleftwork[row];
    }


    for (h = 0; h < height; h++) {

      ysrc = tr.dyc + tr.dyy*h;

      hlow = (int)floor(ysrc + 0.5f);

      if (hlow < 0 && mtop) hlow = -hlow;  // mirror borders
      if (hlow >= height && mbottom) hlow = height + height - hlow - 2;

      w0 = hlow*src_pitch;
      if ((hlow >= 0) && (hlow < height)) {  // incide


        for (row = 0; row < row_size; row++) {

          // xsrc = tr[0]+tr[1]*row;
          // rowleft = floor(xsrc);
          rowleft = rowleftwork[row]; //(int)(xsrc);

          if ((rowleft >= 0) && (rowleft < row_size)) {
            dstp[row] = srcp[w0 + rowleft];
          }
          else if (rowleft < 0 && mleft) {
            if (blurmax > 0) {
              blurlen = std::min(blurmax, -rowleft);
              smoothed = 0;
              for (i = -rowleft - blurlen + 1; i <= -rowleft; i++)
                smoothed += srcp[w0 + i];
              dstp[row] = smoothed / blurlen;   // v. 1.3
            }
            else { // no blur
              dstp[row] = srcp[w0 - rowleft];    // not very precise - may be bicubic?
            }
          }
          else if (rowleft >= row_size && mright) {
            if (blurmax > 0) {
              blurlen = std::min(blurmax, rowleft - row_size + 1);
              smoothed = 0;
              for (i = row_size + row_size - rowleft - 2; i < row_size + row_size - rowleft - 2 + blurlen; i++)
                smoothed += srcp[w0 + i];
              dstp[row] = smoothed / blurlen;  // v. 1.3
            }
            else {// no blur
              dstp[row] = srcp[w0 + row_size + row_size - rowleft - 2];   // not very precise - may be bicubic?
            }
          }
          else  if (border >= 0) {   // if shifted point is out of frame, fill using border value
            dstp[row] = border_px;
          }
        } // end for
      }
      else  if (border >= 0) { // out lines
        for (row = 0; row < row_size; row++) {
          dstp[row] = border_px;
        }
      }

      dstp += dst_pitch; // next line

    }
  }
  //-----------------------------------------------------------------------------
  else { // rotation, zoom and translation - slow

    for (h = 0; h < height; h++) {

      xsrc = tr.dxc + tr.dxy*h;  // part not dependent from row
      ysrc = tr.dyc + tr.dyy*h;

      for (row = 0; row < row_size; row++) {

        rowleft = (int)(xsrc + 0.5f); // use simply fast (int), not floor(), since followed check

                                     // if (xsrc  < rowleft) {
                                     //   rowleft -=1;
                                     // }

        hlow = (int)(ysrc + 0.5f);  // use simply fast  (int), not floor(), since followed check

                                   // if (ysrc <  hlow) {
                                   //   hlow -=1;
                                   // }


        if ((rowleft >= 0) && (rowleft < row_size) && (hlow >= 0) && (hlow < height)) {
          dstp[row] = srcp[hlow*src_pitch + rowleft];
        }
        else { // try fill by mirror. Probability of these cases is small
          if (hlow < 0 && mtop) hlow = -hlow;  // mirror borders
          if (hlow >= height && mbottom) hlow = height + height - hlow - 2;
          if (rowleft < 0 && mleft) rowleft = -rowleft;
          if (rowleft >= row_size && mright) rowleft = row_size + row_size - rowleft - 2;
          // check mirrowed
          if ((rowleft >= 0) && (rowleft < row_size) && (hlow >= 0) && (hlow < height)) {
            dstp[row] = srcp[hlow*src_pitch + rowleft];
          }
          else  if (border >= 0) {   // if shifted point is out of frame, fill using border value
            dstp[row] = border_px;
          }
        }
        xsrc += tr.dxx; // next
        ysrc += tr.dyx;
      } // end for row

      dstp += dst_pitch; // next line
    } //end for h
  } // end if rotation

  delete[] rowleftwork;

}

//****************************************************************************
// move plane of nextp frame to dstp for motion compensation by transform tr[]
// with BILINEAR interpolation of discrete neighbour source pixels
//   t[0] = dxc, t[1] = dxx, t[2] = dxy, t[3] = dyc, t[4] = dyx, t[5] = dyy
//
template <typename pixel_t>
void compensate_plane_bilinear2(uint8_t *dstp8, int dst_pitch, const uint8_t * srcp8, int src_pitch, int row_size, int height, transform tr, int mirror, float border, int blurmax, int bits_per_pixel)
{
  const pixel_t border_px = border >= 0 ? (pixel_t)border : (pixel_t)0; // used only when border >= 0
  // work2row_size is work array, it must have size >= 2*row_size
  dst_pitch /= sizeof(pixel_t);
  src_pitch /= sizeof(pixel_t);  // src_pitch = src->GetRowSize(plane) in bytes
  row_size /= sizeof(pixel_t);   // src_width = src->GetRowSize(plane) in bytes

  pixel_t *dstp = reinterpret_cast<pixel_t *>(dstp8);
  const pixel_t *srcp = reinterpret_cast<const pixel_t *>(srcp8);

  int h, row;
  typename depan_acc<pixel_t>::type pixel;
  int rowleft, hlow;
  float sx, sy;
  // float t0, t1, t2, t3, c0,c1,c2,c3;
  float xsrc, ysrc;
  int w0;
  int intcoef2d[4];
  int ix2, iy2;
  int i, j;
  int inttr0;

  int *rowleftwork = new int[row_size];
  int *ix2work = new int[row_size];

  int intcoef[66]; // 2 * (32 + 1)
  int intcoef2dzoom0[66 * 66]; // [66][66]; 4356
  int *intcoef2dzoom = &intcoef2dzoom0[0]; // pointer

  int w;

  typename depan_acc<pixel_t>::type smoothed;
  int blurlen;

  // for mirror
  int mtop = mirror & MIRROR_TOP;
  int mbottom = mirror & MIRROR_BOTTOM;
  int mleft = mirror & MIRROR_LEFT;
  int mright = mirror & MIRROR_RIGHT;

  int rowgoodstart, rowgoodend, rowbadstart, rowbadend;

  // prepare interpolation coefficients tables
  // for position of xsrc in integer grid
  // sx = (xsrc-rowleft);
  // sy = (ysrc-hlow);
  //
  // cx0 = (1-sx);
  // cx1 = sx;
  //
  // cy0 = (1-sy);
  // cy1 = sy;
  //
  // now sx = i/32, sy = j/32  (discrete approximation)

  // float coeff. are changed by integer coeff. scaled by 32
  for (i = 0; i <= 32; i += 1) {
    intcoef[i * 2] = (32 - i);
    intcoef[i * 2 + 1] = i;

  }

  //	select if rotation, zoom?

  if (tr.dxy == 0 && tr.dyx == 0 && tr.dxx == 1 && tr.dyy == 1) { // only translation - fast

    for (h = 0; h < height; h++) {

      ysrc = tr.dyc + h;
      hlow = (int)floor(ysrc);
      iy2 = 2 * ((int)floor((ysrc - hlow) * 32)); //v.1.8.2

      inttr0 = (int)floor(tr.dxc);
      rowleft = inttr0;
      //			xsrc = tr[0];
      //			rowleft = (int)floor(xsrc);  // low
      ix2 = 2 * ((int)floor((tr.dxc - rowleft) * 32)); //v.1.8.2

      for (j = 0; j < 2; j++) {
        for (i = 0; i < 2; i++) {
          intcoef2d[j * 2 + i] = (intcoef[j + iy2] * intcoef[i + ix2]); // 4 coeff. for bilinear 2D
        }
      }

      if (hlow < 0 && mtop) hlow = -hlow;  // mirror borders
      if (hlow >= height && mbottom) hlow = height + height - hlow - 2;

      w0 = hlow*src_pitch;

      if ((hlow >= 0) && (hlow < height - 1)) {  // middle lines

        if (inttr0 >= 0) {
          rowgoodstart = 0;
          rowgoodend = row_size - 1 - inttr0;
          rowbadstart = rowgoodend;
          rowbadend = row_size;
        }
        else {
          rowbadstart = 0;
          rowbadend = -inttr0;
          rowgoodstart = rowbadend;
          rowgoodend = row_size;
        }
        //				int rowgoodendpaired = (rowgoodend/2)*2; //even - but it was a little not optimal
        int rowgoodendpaired = rowgoodstart + ((rowgoodend - rowgoodstart) / 2) * 2;//even length - small fix in v.1.8
        w = w0 + inttr0 + rowgoodstart;
        for (row = rowgoodstart; row < rowgoodendpaired; row += 2) { // paired unroll for speed
                                                                     // xsrc = tr[0]+row;            // hided simle formulas,
                                                                     // rowleft = (int)floor(xsrc);  // but slow
                                                                     // rowleft = inttr0 + row;
                                                                     // w = w0+rowleft;
                                                                     //  x,y point is in square: (rowleft,hlow) to (rowleft+1,hlow+1)
                                                                     // if ( (rowleft >= 0) && (rowleft<row_size-1)  )
          dstp[row] = descale<pixel_t>(intcoef2d[0] * srcp[w] + intcoef2d[1] * srcp[w + 1] \
            + intcoef2d[2] * srcp[w + src_pitch] + intcoef2d[3] * srcp[w + src_pitch + 1], 10); // i.e. divide by 32*32
          dstp[row + 1] = descale<pixel_t>(intcoef2d[0] * srcp[w + 1] + intcoef2d[1] * srcp[w + 2] \
            + intcoef2d[2] * srcp[w + src_pitch + 1] + intcoef2d[3] * srcp[w + src_pitch + 2], 10); // i.e. divide by 32*32
          w += 2;
        }
        for (row = rowgoodendpaired - 1; row < rowgoodend; row++) { // if odd, process  very last
          w = w0 + inttr0 + row;
          dstp[row] = descale<pixel_t>(intcoef2d[0] * srcp[w] + intcoef2d[1] * srcp[w + 1] + \
            intcoef2d[2] * srcp[w + src_pitch] + intcoef2d[3] * srcp[w + src_pitch + 1], 10); // i.e. divide by 32*32
        }
        for (row = rowbadstart; row < rowbadend; row++) {
          rowleft = inttr0 + row;
          w = w0 + rowleft;

          if (rowleft < 0 && mleft) {
            if (blurmax > 0) {
              blurlen = std::min(blurmax, -rowleft);
              smoothed = 0;
              for (i = -rowleft - blurlen + 1; i <= -rowleft; i++)
                smoothed += srcp[w0 + i];
              dstp[row] = smoothed / blurlen;   // v. 1.3
            }
            else { // no blur
              dstp[row] = srcp[w0 - rowleft];    // not very precise - may be bicubic?
            }
          }
          else if (rowleft >= row_size - 1 && mright) {
            if (blurmax > 0) {
              blurlen = std::min(blurmax, rowleft - row_size + 2); // v.1.10.1
              smoothed = 0;
              for (i = row_size + row_size - rowleft - 2; i < row_size + row_size - rowleft - 2 + blurlen; i++)
                smoothed += srcp[w0 + i];
              dstp[row] = smoothed / blurlen;  // v. 1.3
            }
            else {// no blur
              dstp[row] = srcp[w0 + row_size + row_size - rowleft - 2];   // not very precise - may be bicubic?
            }
          }
          else  if (border >= 0) {   // if shifted point is out of frame, fill using border value
            dstp[row] = border_px;
          }

        } // end for
      }
      else if (hlow == height - 1) { // edge (top, bottom) lines
        for (row = 0; row < row_size; row++) {
          rowleft = inttr0 + row;
          if ((rowleft >= 0) && (rowleft < row_size)) {
            dstp[row] = srcp[w0 + rowleft]; 	// nearest pixel, may be bilinear is better
          }
          else if (rowleft < 0 && mleft) {
            dstp[row] = srcp[w0 - rowleft];
          }
          else if (rowleft >= row_size - 1 && mright) {
            dstp[row] = srcp[w0 + row_size + row_size - rowleft - 2];
          }
          else  if (border >= 0) { // left or right
            dstp[row] = border_px;
          }
        }
      }
      else  if (border >= 0) { // out lines
        for (row = 0; row < row_size; row++) {
          dstp[row] = border_px;
        }
      }

      dstp += dst_pitch; // next line
    }
  }
  //-----------------------------------------------------------------------------
  else if (tr.dxy == 0 && tr.dyx == 0) { // no rotation, only zoom and translation  - fast

                                         // prepare positions   (they are not dependent from h) for fast processing
    for (row = 0; row < row_size; row++) {
      xsrc = tr.dxc + tr.dxx*row;
      rowleftwork[row] = (int)floor(xsrc);
      rowleft = rowleftwork[row];
      ix2work[row] = 2 * ((int)floor((xsrc - rowleft) * 32)); //v1.8.2
    }

    for (j = 0; j < 66; j++) {
      for (i = 0; i < 66; i++) {
        intcoef2dzoom[i] = (intcoef[j] * intcoef[i]); //  coeff. for bilinear 2D
      }
      intcoef2dzoom += 66;
    }
    intcoef2dzoom -= 66 * 66; //restore

    for (h = 0; h < height; h++) {

      ysrc = tr.dyc + tr.dyy*h;

      hlow = (int)floor(ysrc);
      iy2 = 2 * ((int)floor((ysrc - hlow) * 32));//v1.8.2

      if (hlow < 0 && mtop) hlow = -hlow;  // mirror borders
      if (hlow >= height && mbottom) hlow = height + height - hlow - 2;

      w0 = hlow*src_pitch;

      if ((hlow >= 0) && (hlow < height - 1)) {  // incide

        intcoef2dzoom = intcoef2dzoom0;
        intcoef2dzoom += iy2 * 66;


        for (row = 0; row < row_size; row++) {

          // xsrc = tr[0]+tr[1]*row;
          rowleft = rowleftwork[row]; //(int)(xsrc);
          // rowleft = floor(xsrc);

          //  x,y point is in square: (rowleft,hlow) to (rowleft+1,hlow+1)

          if ((rowleft >= 0) && (rowleft < row_size - 1)) {

            // ix2 = 2*((int)((xsrc-rowleft)*32));
            ix2 = ix2work[row];
            w = w0 + rowleft;

            // pixel = ( intcoef[iy2]*(intcoef[ix2]*srcp[w] + intcoef[ix2+1]*srcp[w+1] ) + \
            //           intcoef[iy2+1]*(intcoef[ix2]*srcp[w+src_pitch] + intcoef[ix2+1]*srcp[w+src_pitch+1] ) )/1024;
            pixel = descale<pixel_t>(intcoef2dzoom[ix2] * srcp[w] + intcoef2dzoom[ix2 + 1] * srcp[w + 1] + \
              intcoef2dzoom[ix2 + 66] * srcp[w + src_pitch] + intcoef2dzoom[ix2 + 67] * srcp[w + src_pitch + 1], 10); // v1.6

            // dstp[row] = std::max(std::min(pixel,255),0);
            dstp[row] = pixel;   // maxmin disabled in v1.6
          }
          else if (rowleft < 0 && mleft) {
            if (blurmax > 0) { // 1.13 fix
              blurlen = std::min(blurmax, -rowleft);
              smoothed = 0;
              for (i = -rowleft - blurlen + 1; i <= -rowleft; i++)
                smoothed += srcp[w0 + i];
              dstp[row] = smoothed / blurlen;   // v. 1.3
            }
            else { // no blur
              dstp[row] = srcp[w0 - rowleft];
            }
          }
          else if (rowleft >= row_size - 1 && mright) {
            if (blurmax > 0) {
              blurlen = std::min(blurmax, rowleft - row_size + 2); // v1.10.1
              smoothed = 0;
              for (i = row_size + row_size - rowleft - 2; i < row_size + row_size - rowleft - 2 + blurlen; i++)
                smoothed += srcp[w0 + i];
              dstp[row] = smoothed / blurlen;  // v. 1.3
            }
            else {// no blur
              dstp[row] = srcp[w0 + row_size + row_size - rowleft - 2];   // not very precise - may be bicubic?
            }
          }
          else if (border >= 0) {   // if shifted point is out of frame, fill using border value
            dstp[row] = border_px;
          }
        } // end for
      }
      else if (hlow == height - 1) { // edge ( bottom) lines
        for (row = 0; row < row_size; row++) {
          rowleft = rowleftwork[row];
          if ((rowleft >= 0) && (rowleft < row_size)) {
            dstp[row] = srcp[rowleft + hlow*src_pitch]; 	// nearest pixel, may be bilinear is better
          }
          else  if (border >= 0) { // left or right
            dstp[row] = border_px;
          }
        }
      }
      else  if (border >= 0) { // out lines
        for (row = 0; row < row_size; row++) {
          dstp[row] = border_px;
        }
      }

      dstp += dst_pitch; // next line

    }
  }
  //-----------------------------------------------------------------------------
  else { // rotation, zoom and translation - slow

    for (h = 0; h < height; h++) {

      xsrc = tr.dxc + tr.dxy*h;  // part not dependent from row
      ysrc = tr.dyc + tr.dyy*h;

      for (row = 0; row < row_size; row++) {

        rowleft = (int)(xsrc); // use simply fast (int), not floor(), since followed check >1
        sx = xsrc - rowleft;
        if (sx < 0) {
          sx += 1;
          rowleft -= 1;
        }

        hlow = (int)(ysrc);  // use simply fast  (int), not floor(), since followed check >1
        sy = ysrc - hlow;
        if (sy < 0) {
          sy += 1;
          hlow -= 1;
        }

        //  x,y point is in square: (rowleft,hlow) to (rowleft+1,hlow+1)


        if ((rowleft >= 0) && (rowleft < row_size - 1) && (hlow >= 0) && (hlow < height - 1)) {

          ix2 = ((int)(sx * 32)) << 1; // i.e. *2
          iy2 = ((int)(sy * 32)) << 1;   // i.e. *2
          w0 = rowleft + hlow*src_pitch;

          pixel = descale<pixel_t>((intcoef[ix2] * srcp[w0] + intcoef[ix2 + 1] * srcp[w0 + 1])*intcoef[iy2] + \
            (intcoef[ix2] * srcp[w0 + src_pitch] + intcoef[ix2 + 1] * srcp[w0 + src_pitch + 1])*intcoef[iy2 + 1], 10);

          //					dstp[row] = std::max(std::min(pixel,255),0);
          dstp[row] = pixel;       //maxmin disabled in v1.6
        }
        else {
          if (hlow < 0 && mtop) hlow = -hlow;  // mirror borders
          if (hlow >= height && mbottom) hlow = height + height - hlow - 2;
          if (rowleft < 0 && mleft) rowleft = -rowleft;
          if (rowleft >= row_size && mright) rowleft = row_size + row_size - rowleft - 2;
          // check mirrowed
          if ((rowleft >= 0) && (rowleft < row_size) && (hlow >= 0) && (hlow < height)) {
            dstp[row] = srcp[hlow*src_pitch + rowleft];
          }
          else  if (border >= 0) {   // if shifted point is out of frame, fill using border value
            dstp[row] = border_px;
          }
        }
        xsrc += tr.dxx;  // next
        ysrc += tr.dyx;
      } // end for row

      dstp += dst_pitch; // next line
    } //end for h
  } // end if rotation

  delete[] rowleftwork;
  delete[] ix2work;
}

//****************************************************************************
// move plane of nextp frame to dstp for motion compensation by transform tr[]
// with BICUBIC interpolation of discrete neighbour source pixels
//
//   t[0] = dxc, t[1] = dxx, t[2] = dxy, t[3] = dyc, t[4] = dyx, t[5] = dyy
//
template <typename pixel_t>
void compensate_plane_bicubic2(uint8_t *dstp8, int dst_pitch, const uint8_t * srcp8, int src_pitch, int row_size, int height, transform tr, int mirror, float border, int blurmax, int bits_per_pixel)
{
  const pixel_t border_px = border >= 0 ? (pixel_t)border : (pixel_t)0; // used only when border >= 0
  dst_pitch /= sizeof(pixel_t);
  src_pitch /= sizeof(pixel_t);  // src_pitch = src->GetRowSize(plane) in bytes
  row_size /= sizeof(pixel_t);   // src_width = src->GetRowSize(plane) in bytes

  pixel_t *dstp = reinterpret_cast<pixel_t *>(dstp8);
  const pixel_t *srcp = reinterpret_cast<const pixel_t *>(srcp8);

  int h, row;
  typename depan_acc<pixel_t>::type pixel;
  int rowleft, hlow;
  float sx, sy;
  //	float t0, t1, t2, t3, c0,c1,c2,c3;
  float xsrc, ysrc;
  int w0;
  int ix4, iy4;
  int inttr0, inttr3;
  int *rowleftwork = new int[row_size];
  int *ix4work = new int[row_size]; 
  int *intcoef = new int[4*(256 + 1)];

  //     int for pixel_size uint8_t
  // int64_t for pixel_size uint16_t, otherwise int overflow in intermediate calculations
  // float: float
  typename std::conditional < std::is_floating_point<pixel_t>::value, float,
    typename std::conditional < sizeof(pixel_t) == 1, int, int64_t >::type >::type ts[4];
  int intcoef2d[16];

  int w;
  typename depan_acc<pixel_t>::type smoothed;
  int blurlen;

  // for mirror
  int mtop = mirror & MIRROR_TOP;
  int mbottom = mirror & MIRROR_BOTTOM;
  int mleft = mirror & MIRROR_LEFT;
  int mright = mirror & MIRROR_RIGHT;

  const int pixel_max = std::is_floating_point<pixel_t>::value ? 0 : (1 << bits_per_pixel) - 1; // float: not limited
  // prepare interpolation coefficients tables
  // for position of xsrc in integer grid
  //		sx = (xsrc-rowleft);
  //		sy = (ysrc-hlow);
  //
  //			cx0 = -sx*(1-sx)*(1-sx);
  //			cx1 = (1-2*sx*sx+sx*sx*sx);
  //			cx2 =  sx*(1+sx-sx*sx);
  //			cx3 =  -sx*sx*(1-sx);
  //
  //			cy0 = -sy*(1-sy)*(1-sy);
  //			cy1 = (1-2*sy*sy+sy*sy*sy);
  //			cy2 =  sy*(1+sy-sy*sy);
  //			cy3 =  -sy*sy*(1-sy);
  //
  // now sx = i/256, sy = j/256  (discrete approximation)

  // float coeff. are changed by integer coeff. scaled by 256*256*256/8192 = 2048
  for (int i = 0; i <= 256; i++) { // 257 steps, 1028 numbers
    intcoef[i * 4] = -((i*(256 - i)*(256 - i))) / 8192;
    intcoef[i * 4 + 1] = (256 * 256 * 256 - 2 * 256 * i*i + i*i*i) / 8192;
    intcoef[i * 4 + 2] = (i*(256 * 256 + 256 * i - i*i)) / 8192;
    intcoef[i * 4 + 3] = -(i*i*(256 - i)) / 8192;
    // max: 24 bit(8+8+8) / 13 bit(8192) = 11 bits 
  }

  // select if rotation, zoom

  if (tr.dxy == 0 && tr.dyx == 0 && tr.dxx == 1 && tr.dyy == 1) { // only translation - fast

    for (h = 0; h < height; h++) {

      ysrc = tr.dyc + h;
      inttr3 = (int)floor(tr.dyc);
      hlow = (int)floor(ysrc);
      iy4 = 4 * ((int)((ysrc - hlow) * 256));

      inttr0 = (int)floor(tr.dxc);
      rowleft = inttr0;
      // xsrc = tr[0];
      // rowleft = (int)floor(xsrc);  // low
      ix4 = 4 * ((int)((tr.dxc - inttr0) * 256));

      int sum2d = 0;
      int imax = 0;
      for (int j = 0; j < 4; j++) {
        for (int i = 0; i < 4; i++) {
          const int c = intcoef[j + iy4] * intcoef[i + ix4];
          intcoef2d[j * 4 + i] = (c + (c >= 0 ? 1024 : -1024)) / 2048; // rounded
          // 16 coeff. for bicubic 2D, scaled by 2048 (11 bits)
          sum2d += intcoef2d[j * 4 + i];
          if (intcoef2d[j * 4 + i] > intcoef2d[imax]) imax = j * 4 + i;
        }
      }
      // Weights must sum to exactly 2048, otherwise flat areas change. Up to DePan 2.15 (Fizick's original included)
      // the weights were truncated, the sum was 2046..2051:
      // a flat area of value v became v * sum / 2048, visible from 12 bits (16 bit mid grey: -32..+48)
      intcoef2d[imax] += 2048 - sum2d;

      if (hlow < 0 && mtop) hlow = -hlow;  // mirror borders
      if (hlow >= height && mbottom) hlow = height + height - hlow - 2;

      w0 = hlow*src_pitch;

      if ((hlow >= 1) && (hlow < height - 2)) {  // middle lines

        for (row = 0; row < row_size; row++) {

          rowleft = inttr0 + row;

          // xsrc = tr[0]+row;

          // x,y point is in square: (rowleft,hlow) to (rowleft+1,hlow+1)

          if ((rowleft >= 1) && (rowleft < row_size - 2)) {
            w = w0 + rowleft;

            // max (if pixel==16 bit) 
            // Intermediate result 1: one tag: (11+16=27 bits bit)
            // Intermediate result 2: same 27 bit magnitude, but max of 31 bit temporary result. No danger of *4 after summing up of 16 tags, coefficients are only weights.
            // Finally >> 11 (/2048) --> 27-11 = 16 bits
            const pixel_t *srcp_w = &srcp[w]; // help compiler
            pixel =
              descale<pixel_t>(intcoef2d[0] * srcp_w[-src_pitch - 1] + intcoef2d[1] * srcp_w[-src_pitch] + intcoef2d[2] * srcp_w[-src_pitch + 1] + intcoef2d[3] * srcp_w[-src_pitch + 2] + \
                intcoef2d[4] * srcp_w[-1] + intcoef2d[5] * srcp_w[0] + intcoef2d[6] * srcp_w[+1] + intcoef2d[7] * srcp_w[+2] + \
                intcoef2d[8] * srcp_w[src_pitch - 1] + intcoef2d[9] * srcp_w[src_pitch] + intcoef2d[10] * srcp_w[src_pitch + 1] + intcoef2d[11] * srcp_w[src_pitch + 2] + \
                intcoef2d[12] * srcp_w[src_pitch * 2 - 1] + intcoef2d[13] * srcp_w[src_pitch * 2] + intcoef2d[14] * srcp_w[src_pitch * 2 + 1] + intcoef2d[15] * srcp_w[src_pitch * 2 + 2],
                11);  // i.e. /2048, rounded (+1024 rounding: fix in 1.13.1)

            dstp[row] = limit_px<pixel_t>(pixel, pixel_max); // limit

          }
          else if (rowleft < 0 && mleft) {
            if (blurmax > 0) {
              blurlen = std::min(blurmax, -rowleft);
              smoothed = 0;
              for (int i = -rowleft - blurlen + 1; i <= -rowleft; i++)
                smoothed += srcp[w0 + i];
              dstp[row] = smoothed / blurlen;   // v. 1.3
            }
            else { // no blur
              dstp[row] = srcp[w0 - rowleft];    // not very precise - may be bicubic?
            }
          }
          else if (rowleft >= row_size && mright) {
            if (blurmax > 0) {
              blurlen = std::min(blurmax, rowleft - row_size + 1);
              smoothed = 0;
              for (int i = row_size + row_size - rowleft - 2; i < row_size + row_size - rowleft - 2 + blurlen; i++)
                smoothed += srcp[w0 + i];
              dstp[row] = smoothed / blurlen;  // v. 1.3
            }
            else {// no blur
              dstp[row] = srcp[w0 + row_size + row_size - rowleft - 2];   // not very precise - may be bicubic?
            }
          }
          else if (rowleft == 0 || rowleft == row_size - 1 || rowleft == row_size - 2) { // edges
            dstp[row] = srcp[w0 + rowleft];
          }
          else  if (border >= 0) {   // if shifted point is out of frame, fill using border value
            dstp[row] = border_px;
          }

        } // end for
      }
      else if (hlow == 0 || hlow == height - 2) { // near edge (top-1, bottom-1) lines
        for (row = 0; row < row_size; row++) {
          rowleft = inttr0 + row;
          sx = tr.dxc - inttr0;
          sy = tr.dyc - inttr3;
          if ((rowleft >= 0) && (rowleft < row_size - 1)) { // bug fixed for right edge in v.1.1.1
            w = w0 + rowleft;
            dstp[row] = round_f<pixel_t>((1.0f - sy)*((1.0f - sx)*srcp[w] + sx*srcp[w + 1]) + \
              sy*((1.0f - sx)*srcp[w + src_pitch] + sx*srcp[w + src_pitch + 1])); // bilinear
          }
          else if (rowleft == row_size - 1) { // added in v.1.1.1
            dstp[row] = srcp[rowleft + w0];
          }
          else if (rowleft < 0 && mleft) {
            dstp[row] = srcp[w0 - rowleft];       // not very precise - may be bicubic?
          }
          else if (rowleft >= row_size && mright) {
            dstp[row] = srcp[w0 + row_size + row_size - rowleft - 2];
          }
          else  if (border >= 0) { // left or right
            dstp[row] = border_px;
          }
        }
      }
      else if (hlow == height - 1) { // bottom line
        for (row = 0; row < row_size; row++) {
          rowleft = inttr0 + row;
          if (rowleft >= 0 && rowleft < row_size) {
            dstp[row] = srcp[w0 + rowleft];
          }
          else if (rowleft < 0 && mleft) {
            dstp[row] = srcp[w0 - rowleft];       // not very precise - may be bicubic?
          }
          else if (rowleft >= row_size && mright) {
            dstp[row] = srcp[w0 + row_size + row_size - rowleft - 2];
          }
          else  if (border >= 0) { // left or right
            dstp[row] = border_px;
          }
        }
      }
      else  if (border >= 0) { // out lines
        for (row = 0; row < row_size; row++) {
          dstp[row] = border_px;
        }
      }

      dstp += dst_pitch; // next line
    }
  }
  //-----------------------------------------------------------------------------
  else if (tr.dxy == 0 && tr.dyx == 0) { 
    // no rotation, only zoom and translation  - fast
    // prepare positions   (they are not dependent from h) for fast processing
    for (row = 0; row < row_size; row++) {
      xsrc = tr.dxc + tr.dxx*row;
      rowleftwork[row] = (int)floor(xsrc);
      rowleft = rowleftwork[row];
      ix4work[row] = 4 * ((int)((xsrc - rowleft) * 256));
    }


    for (h = 0; h < height; h++) {

      ysrc = tr.dyc + tr.dyy*h;

      hlow = (int)floor(ysrc);
      iy4 = 4 * ((int)((ysrc - hlow) * 256));

      sy = ysrc - hlow;

      if (hlow < 0 && mtop) hlow = -hlow;  // mirror borders
      if (hlow >= height && mbottom) hlow = height + height - hlow - 2;

      w0 = hlow*src_pitch;
      if ((hlow >= 1) && (hlow < height - 2)) {  // incide

        for (row = 0; row < row_size; row++) {

          // xsrc = tr[0]+tr[1]*row;
          // rowleft = floor(xsrc);
          rowleft = rowleftwork[row]; //(int)(xsrc);

          //  x,y point is in square: (rowleft,hlow) to (rowleft+1,hlow+1)

          if ((rowleft >= 1) && (rowleft < row_size - 2)) {

            // ix4 = 4*((int)((xsrc-rowleft)*256));
            ix4 = ix4work[row];
            w = w0 + rowleft;


            srcp -= src_pitch;         // prev line
            ts[0] = (intcoef[ix4] * srcp[w - 1] + intcoef[ix4 + 1] * srcp[w] + intcoef[ix4 + 2] * srcp[w + 1] + intcoef[ix4 + 3] * srcp[w + 2]);
            srcp += src_pitch;         // next line
            ts[1] = (intcoef[ix4] * srcp[w - 1] + intcoef[ix4 + 1] * srcp[w] + intcoef[ix4 + 2] * srcp[w + 1] + intcoef[ix4 + 3] * srcp[w + 2]);
            srcp += src_pitch;         // next line
            ts[2] = (intcoef[ix4] * srcp[w - 1] + intcoef[ix4 + 1] * srcp[w] + intcoef[ix4 + 2] * srcp[w + 1] + intcoef[ix4 + 3] * srcp[w + 2]);
            srcp += src_pitch;         // next line
            ts[3] = (intcoef[ix4] * srcp[w - 1] + intcoef[ix4 + 1] * srcp[w] + intcoef[ix4 + 2] * srcp[w + 1] + intcoef[ix4 + 3] * srcp[w + 2]);

            srcp -= (src_pitch << 1);  // restore pointer, changed to shift in v 1.1.1

            pixel = descale<pixel_t>(intcoef[iy4] * ts[0] + intcoef[iy4 + 1] * ts[1] + intcoef[iy4 + 2] * ts[2] + intcoef[iy4 + 3] * ts[3], 22); // 22=2*11 bit (2*2048) scale factor

            dstp[row] = limit_px<pixel_t>(pixel, pixel_max); // limit
          }
          else if (rowleft < 0 && mleft) {
            if (blurmax > 0) {
              blurlen = std::min(blurmax, -rowleft);
              smoothed = 0;
              for (int i = -rowleft - blurlen + 1; i <= -rowleft; i++)
                smoothed += srcp[w0 + i];
              dstp[row] = smoothed / blurlen;   // v. 1.3
            }
            else { // no blur
              dstp[row] = srcp[w0 - rowleft];    // not very precise - may be bicubic?
            }
          }
          else if (rowleft >= row_size && mright) {
            if (blurmax > 0) {
              blurlen = std::min(blurmax, rowleft - row_size + 1);
              smoothed = 0;
              for (int i = row_size + row_size - rowleft - 2; i < row_size + row_size - rowleft - 2 + blurlen; i++)
                smoothed += srcp[w0 + i];
              dstp[row] = smoothed / blurlen;  // v. 1.3
            }
            else {// no blur
              dstp[row] = srcp[w0 + row_size + row_size - rowleft - 2];   // not very precise - may be bicubic?
            }
          }
          else if (rowleft == 0 || rowleft == row_size - 1 || rowleft == row_size - 2) { // edges
            dstp[row] = srcp[w0 + rowleft];
          }
          else  if (border >= 0) {   // if shifted point is out of frame, fill using border value
            dstp[row] = border_px;
          }
        } // end for
      }
      else if (hlow == 0 || hlow == height - 2) { // near edge (top-1, bottom-1) lines
        for (row = 0; row < row_size; row++) {
          rowleft = rowleftwork[row];
          if ((rowleft >= 0) && (rowleft < row_size - 1)) { // bug fixed for right bound in v.1.10.0
            xsrc = tr.dxc + tr.dxx*row;
            sx = xsrc - rowleft;
            w = w0 + rowleft;
            pixel = round_f<pixel_t>((1.0f - sy)*((1.0f - sx)*srcp[w] + sx*srcp[w + 1]) + \
              sy*((1.0f - sx)*srcp[w + src_pitch] + sx*srcp[w + src_pitch + 1])); // bilinear
            dstp[row] = limit_px<pixel_t>(pixel, pixel_max);
          }
          else if (rowleft == row_size - 1) { // added in v.1.1.1
            dstp[row] = srcp[rowleft + w0];
          }
          else if (rowleft < 0 && mleft) {
            dstp[row] = srcp[w0 - rowleft];       // not very precise - may be bicubic?
          }
          else if (rowleft >= row_size && mright) {
            dstp[row] = srcp[w0 + row_size + row_size - rowleft - 2];
          }
          else  if (border >= 0) { // left or right
            dstp[row] = border_px;
          }
        }
      }
      else if (hlow == height - 1) { // bottom line
        for (row = 0; row < row_size; row++) {
          rowleft = rowleftwork[row];
          if (rowleft >= 0 && rowleft < row_size) {
            dstp[row] = avg2<pixel_t>(srcp[w0 + rowleft], srcp[w0 + rowleft - src_pitch]); // for some smoothing
          }
          else if (rowleft < 0 && mleft) {
            dstp[row] = srcp[w0 - rowleft];
          }
          else if (rowleft >= row_size && mright) {
            dstp[row] = srcp[w0 + row_size + row_size - rowleft - 2];
          }
          else  if (border >= 0) { // left or right
            dstp[row] = border_px;
          }
        }
      }
      else  if (border >= 0) { // out lines
        for (row = 0; row < row_size; row++) {
          dstp[row] = border_px;
        }
      }

      dstp += dst_pitch; // next line

    }
  }
  //-----------------------------------------------------------------------------
  else { // rotation, zoom and translation - slow

    for (h = 0; h < height; h++) {

      for (row = 0; row < row_size; row++) {

        xsrc = tr.dxc + tr.dxx*row + tr.dxy*h;
        ysrc = tr.dyc + tr.dyx*row + tr.dyy*h;
        rowleft = (int)(xsrc); // use simply fast (int), not floor(), since followed check >1
        if (xsrc < rowleft) {
          rowleft -= 1;
        }

        hlow = (int)(ysrc);  // use simply fast  (int), not floor(), since followed check >1
        if (ysrc < hlow) {
          hlow -= 1;
        }

        //  x,y point is in square: (rowleft,hlow) to (rowleft+1,hlow+1)

        if ((rowleft >= 1) && (rowleft < row_size - 2) && (hlow >= 1) && (hlow < height - 2)) {

          ix4 = 4 * ((int)((xsrc - rowleft) * 256));

          w0 = rowleft + hlow*src_pitch;

          srcp -= src_pitch;         // prev line
          ts[0] = (intcoef[ix4] * srcp[w0 - 1] + intcoef[ix4 + 1] * srcp[w0] + intcoef[ix4 + 2] * srcp[w0 + 1] + intcoef[ix4 + 3] * srcp[w0 + 2]);
          srcp += src_pitch;         // next line
          ts[1] = (intcoef[ix4] * srcp[w0 - 1] + intcoef[ix4 + 1] * srcp[w0] + intcoef[ix4 + 2] * srcp[w0 + 1] + intcoef[ix4 + 3] * srcp[w0 + 2]);
          srcp += src_pitch;         // next line
          ts[2] = (intcoef[ix4] * srcp[w0 - 1] + intcoef[ix4 + 1] * srcp[w0] + intcoef[ix4 + 2] * srcp[w0 + 1] + intcoef[ix4 + 3] * srcp[w0 + 2]);
          srcp += src_pitch;         // next line
          ts[3] = (intcoef[ix4] * srcp[w0 - 1] + intcoef[ix4 + 1] * srcp[w0] + intcoef[ix4 + 2] * srcp[w0 + 1] + intcoef[ix4 + 3] * srcp[w0 + 2]);

          srcp -= (src_pitch << 1);  // restore pointer, changed to shift in v.1.1.1


          iy4 = ((int)((ysrc - hlow) * 256)) << 2; //changed to shift in v.1.1.1

          // 16 bit samples: 32 bit overflow. ts[] is int64_t for word sized pixels
          pixel = descale<pixel_t>(intcoef[iy4] * ts[0] + intcoef[iy4 + 1] * ts[1] + intcoef[iy4 + 2] * ts[2] + intcoef[iy4 + 3] * ts[3], 22); // 22=2*11 scale factor 
          dstp[row] = limit_px<pixel_t>(pixel, pixel_max); // limit
        }
        else {
          if (hlow < 0 && mtop) hlow = -hlow;  // mirror borders
          if (hlow >= height && mbottom) hlow = height + height - hlow - 2;
          if (rowleft < 0 && mleft) rowleft = -rowleft;
          if (rowleft >= row_size && mright) rowleft = row_size + row_size - rowleft - 2;
          // check mirrowed
          if ((rowleft >= 0) && (rowleft < row_size) && (hlow >= 0) && (hlow < height)) {
            dstp[row] = srcp[hlow*src_pitch + rowleft];
          }
          else  if (border >= 0) {   // if shifted point is out of frame, fill using border value
            dstp[row] = border_px;
          }
        }
      } // end for row

      dstp += dst_pitch; // next line
    } //end for h
  } // end if rotation

  delete[] rowleftwork;
  delete[] ix4work;
  delete[] intcoef;

}

// instantiate
template void compensate_plane_nearest2<uint8_t>(uint8_t *dstp8, int dst_pitch, const uint8_t * srcp8, int src_pitch, int src_width, int src_height, transform tr, int mirror, float border, int blurmax, int bits_per_pixel);
template void compensate_plane_nearest2<uint16_t>(uint8_t *dstp8, int dst_pitch, const uint8_t * srcp8, int src_pitch, int src_width, int src_height, transform tr, int mirror, float border, int blurmax, int bits_per_pixel);
template void compensate_plane_nearest2<float>(uint8_t *dstp8, int dst_pitch, const uint8_t * srcp8, int src_pitch, int src_width, int src_height, transform tr, int mirror, float border, int blurmax, int bits_per_pixel);

template void compensate_plane_bilinear2<uint8_t>(uint8_t *dstp8, int dst_pitch, const uint8_t * srcp8, int src_pitch, int row_size, int height, transform tr, int mirror, float border, int blurmax, int bits_per_pixel);
template void compensate_plane_bilinear2<uint16_t>(uint8_t *dstp8, int dst_pitch, const uint8_t * srcp8, int src_pitch, int row_size, int height, transform tr, int mirror, float border, int blurmax, int bits_per_pixel);
template void compensate_plane_bilinear2<float>(uint8_t *dstp8, int dst_pitch, const uint8_t * srcp8, int src_pitch, int row_size, int height, transform tr, int mirror, float border, int blurmax, int bits_per_pixel);

template void compensate_plane_bicubic2<uint8_t>(uint8_t *dstp8, int dst_pitch, const uint8_t * srcp8, int src_pitch, int row_size, int height, transform tr, int mirror, float border, int blurmax, int bits_per_pixel);
template void compensate_plane_bicubic2<uint16_t>(uint8_t *dstp8, int dst_pitch, const uint8_t * srcp8, int src_pitch, int row_size, int height, transform tr, int mirror, float border, int blurmax, int bits_per_pixel);
template void compensate_plane_bicubic2<float>(uint8_t *dstp8, int dst_pitch, const uint8_t * srcp8, int src_pitch, int row_size, int height, transform tr, int mirror, float border, int blurmax, int bits_per_pixel);

template<typename pixel_t>
static void compensate_plane_t(int subpixel, uint8_t *dstp8, int dst_pitch, const uint8_t * srcp8, int src_pitch, int row_size, int height, transform tr, int mirror, float border, int blurmax, int bits_per_pixel)
{
  if (subpixel == 2)
    compensate_plane_bicubic2<pixel_t>(dstp8, dst_pitch, srcp8, src_pitch, row_size, height, tr, mirror, border, blurmax, bits_per_pixel);
  else if (subpixel == 1)
    compensate_plane_bilinear2<pixel_t>(dstp8, dst_pitch, srcp8, src_pitch, row_size, height, tr, mirror, border, blurmax, bits_per_pixel);
  else
    compensate_plane_nearest2<pixel_t>(dstp8, dst_pitch, srcp8, src_pitch, row_size, height, tr, mirror, border, blurmax, bits_per_pixel);
}

void compensate_plane2(int subpixel, int pixelsize, uint8_t *dstp8, int dst_pitch, const uint8_t * srcp8, int src_pitch, int row_size, int height, transform tr, int mirror, float border, int blurmax, int bits_per_pixel)
{
  if (pixelsize == 1)
    compensate_plane_t<uint8_t>(subpixel, dstp8, dst_pitch, srcp8, src_pitch, row_size, height, tr, mirror, border, blurmax, bits_per_pixel);
  else if (pixelsize == 2)
    compensate_plane_t<uint16_t>(subpixel, dstp8, dst_pitch, srcp8, src_pitch, row_size, height, tr, mirror, border, blurmax, bits_per_pixel);
  else // 32 bit float
    compensate_plane_t<float>(subpixel, dstp8, dst_pitch, srcp8, src_pitch, row_size, height, tr, mirror, border, blurmax, bits_per_pixel);
}

void fill_plane(uint8_t *dstp8, int dst_pitch, int row_size, int height, float value, int pixelsize)
{
  for (int y = 0; y < height; y++) {
    if (pixelsize == 1)
      std::fill_n(dstp8, row_size, (uint8_t)value);
    else if (pixelsize == 2)
      std::fill_n(reinterpret_cast<uint16_t *>(dstp8), row_size / 2, (uint16_t)value);
    else
      std::fill_n(reinterpret_cast<float *>(dstp8), row_size / 4, value);
    dstp8 += dst_pitch;
  }
}


//****************************************************************************
// move plane of nextp frame to dstp for motion compensation by trc, trm with NEAREST pixels
//
