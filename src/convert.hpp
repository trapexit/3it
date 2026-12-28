/*
  ISC License

  Copyright (c) 2022, Antonio SJ Musumeci <trapexit@spawn.link>

  Permission to use, copy, modify, and/or distribute this software for any
  purpose with or without fee is hereby granted, provided that the above
  copyright notice and this permission notice appear in all copies.

  THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
  WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
  MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
  ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
  WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
  ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
  OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
*/

#pragma once

#include "bitmap.hpp"
#include "bitmaps.hpp"
#include "pdat.hpp"
#include "plut.hpp"
#include "span.hpp"
#include "types_ints.h"

#include <filesystem>


struct CelType
{
  u8   bpp    = 0;
  bool lrform = false;
  bool packed = false;
  bool coded  = false;

  constexpr u8
  switchable() const
  {
    return static_cast<u8>(((coded  ? 1u : 0u) << 7) |
                           ((packed ? 1u : 0u) << 6) |
                           ((lrform ? 1u : 0u) << 5) |
                           (bpp & 0x1Fu));
  }
};

namespace convert
{
  void banner_to_bitmap(cspan<u8>  data,
                        BitmapVec &bitmaps);
  void cel_to_bitmap(cspan<u8>  data,
                     BitmapVec &bitmaps);
  void anim_to_bitmap(cspan<u8>  data,
                      BitmapVec &bitmaps);
  void imag_to_bitmap(cspan<u8>  data,
                      BitmapVec &bitmaps);
  void lrform_to_bitmap(cspan<u8>  data,
                        BitmapVec &bitmaps);  
  void nfs_shpm_to_bitmap(cspan<u8>  data,
                          BitmapVec &bitmaps);
  void nfs_wwww_to_bitmap(cspan<u8>  data,
                          BitmapVec &bitmaps);

  void to_bitmap(cspan<u8>  data,
                 BitmapVec &bitmaps);
  void to_bitmap(const std::filesystem::path &filepath,
                 BitmapVec                   &bitmaps);

  bool is_lossless_rgb332_rep8(const Bitmap &bitmap);

  bool bitmap_to_cel(const Bitmap  &bitmap,
                     const CelType &celtype,
                     ByteVec       &pdat,
                     PLUT          &plut,
                     bool           allow_zero_transparency = true,
                     bool           prefer_speed            = false,
                     u32           *custom_ppmpc            = nullptr,
                     bool           optimize_slack          = true,
                     bool           allow_dual_pmode        = false);

  bool bitmap_to_uncoded_unpacked_lrform_16bpp(const Bitmap &bitmap,
                                               ByteVec      &pdat,
                                               bool          allow_zero_transparency = false);

  bool bitmap_to_uncoded_unpacked_linear_8bpp(const Bitmap &bitmap,
                                              ByteVec      &pdat,
                                              bool          allow_zero_transparency = false);
  bool bitmap_to_uncoded_unpacked_linear_16bpp(const Bitmap &bitmap,
                                               ByteVec      &pdat,
                                               bool          allow_zero_transparency = false);

  bool bitmap_to_uncoded_packed_linear_8bpp(const Bitmap &bitmap,
                                            ByteVec      &pdat,
                                            bool          allow_zero_transparency = true,
                                            bool          prefer_speed            = false,
                                            bool          optimize_slack          = true);
  bool bitmap_to_uncoded_packed_linear_16bpp(const Bitmap &bitmap,
                                             ByteVec      &pdat,
                                             bool          allow_zero_transparency = true,
                                             bool          prefer_speed            = false,
                                             bool          optimize_slack          = true);

  bool bitmap_to_coded_unpacked_linear_1bpp(const Bitmap &bitmap,
                                            ByteVec      &pdat,
                                            PLUT         &plut,
                                            bool          allow_zero_transparency = false);
  bool bitmap_to_coded_unpacked_linear_2bpp(const Bitmap &bitmap,
                                            ByteVec      &pdat,
                                            PLUT         &plut,
                                            bool          allow_zero_transparency = false);
  bool bitmap_to_coded_unpacked_linear_4bpp(const Bitmap &bitmap,
                                            ByteVec      &pdat,
                                            PLUT         &plut,
                                            bool          allow_zero_transparency = false);
  bool bitmap_to_coded_unpacked_linear_6bpp(const Bitmap &bitmap,
                                            ByteVec      &pdat,
                                            PLUT         &plut,
                                            bool          allow_zero_transparency = false,
                                            u32          *custom_ppmpc            = nullptr,
                                            bool          allow_dual_pmode        = false);
  bool bitmap_to_coded_unpacked_linear_8bpp(const Bitmap &bitmap,
                                            ByteVec      &pdat,
                                            PLUT         &plut,
                                            bool          allow_zero_transparency = false,
                                            u32          *custom_ppmpc            = nullptr,
                                            bool          allow_dual_pmode        = false);
  bool bitmap_to_coded_unpacked_linear_16bpp(const Bitmap &bitmap,
                                             ByteVec      &pdat,
                                             PLUT         &plut,
                                             bool          allow_zero_transparency = false);

  bool bitmap_to_coded_packed_linear_1bpp(const Bitmap &bitmap,
                                          ByteVec      &pdat,
                                          PLUT         &plut,
                                          bool          allow_zero_transparency = true,
                                          bool          prefer_speed            = false,
                                          bool          optimize_slack          = true);
  bool bitmap_to_coded_packed_linear_2bpp(const Bitmap &bitmap,
                                          ByteVec      &pdat,
                                          PLUT         &plut,
                                          bool          allow_zero_transparency = true,
                                          bool          prefer_speed            = false,
                                          bool          optimize_slack          = true);
  bool bitmap_to_coded_packed_linear_4bpp(const Bitmap &bitmap,
                                          ByteVec      &pdat,
                                          PLUT         &plut,
                                          bool          allow_zero_transparency = true,
                                          bool          prefer_speed            = false,
                                          bool          optimize_slack          = true);
  bool bitmap_to_coded_packed_linear_6bpp(const Bitmap &bitmap,
                                          ByteVec      &pdat,
                                          PLUT         &plut,
                                          bool          allow_zero_transparency = true,
                                          bool          prefer_speed            = false,
                                          u32          *custom_ppmpc            = nullptr,
                                          bool          optimize_slack          = true,
                                          bool          allow_dual_pmode        = false);
  bool bitmap_to_coded_packed_linear_8bpp(const Bitmap &bitmap,
                                          ByteVec      &pdat,
                                          PLUT         &plut,
                                          bool          allow_zero_transparency = true,
                                          bool          prefer_speed            = false,
                                          u32          *custom_ppmpc            = nullptr,
                                          bool          optimize_slack          = true,
                                          bool          allow_dual_pmode        = false);
  bool bitmap_to_coded_packed_linear_16bpp(const Bitmap &bitmap,
                                           ByteVec      &pdat,
                                           PLUT         &plut,
                                           bool          allow_zero_transparency = true,
                                           bool          prefer_speed            = false,
                                           bool          optimize_slack          = true);

  void uncoded_unpacked_linear_8bpp_to_bitmap(cPDAT   pdat,
                                              Bitmap &bitmap);
  void uncoded_unpacked_linear_rep8_8bpp_to_bitmap(cPDAT   pdat,
                                                   Bitmap &bitmap);
  void uncoded_unpacked_linear_16bpp_to_bitmap(cPDAT   pdat,
                                               Bitmap &bitmap);

  void uncoded_unpacked_lrform_16bpp_to_bitmap(cPDAT   pdat,
                                               Bitmap &bitmap);

  void uncoded_packed_linear_8bpp_to_bitmap(cPDAT   pdat,
                                            Bitmap &bitmap,
                                            bool    rep8 = false);
  void uncoded_packed_linear_16bpp_to_bitmap(cPDAT   pdat,
                                             Bitmap &bitmap);

  void coded_packed_linear_1bpp_to_bitmap(cPDAT       pdat,
                                          const PLUT &plut,
                                          const u8    pluta,
                                          Bitmap     &bitmap);
  void coded_packed_linear_2bpp_to_bitmap(cPDAT       pdat,
                                          const PLUT &plut,
                                          const u8    pluta,
                                          Bitmap     &bitmap);
  void coded_packed_linear_4bpp_to_bitmap(cPDAT       pdat,
                                          const PLUT &plut,
                                          const u8    pluta,
                                          Bitmap     &bitmap);
  void coded_packed_linear_6bpp_to_bitmap(cPDAT       pdat,
                                          const PLUT &plut,
                                          const u8    pluta,
                                          Bitmap     &bitmap,
                                          const u32   pixc      = 0x1F001F00,
                                          const u32   ccb_flags = 0);
  void coded_packed_linear_8bpp_to_bitmap(cPDAT       pdat,
                                          const PLUT &plut,
                                          const u32   pdv0,
                                          Bitmap     &bitmap,
                                          const u32   pdv1      = 0xFFFFFFFFu,
                                          const u32   ccb_flags = 0);
  void coded_packed_linear_16bpp_to_bitmap(cPDAT       pdat,
                                           const PLUT &plut,
                                           const u8    pluta,
                                           Bitmap     &bitmap,
                                           const u32   pixc      = 0x1F001F00,
                                           const u32   ccb_flags = 0);

  void coded_unpacked_linear_1bpp_to_bitmap(cPDAT       pdat,
                                            const PLUT &plut,
                                            const u8    pluta,
                                            Bitmap     &bitmap);
  void coded_unpacked_linear_2bpp_to_bitmap(cPDAT       pdat,
                                            const PLUT &plut,
                                            const u8    pluta,
                                            Bitmap     &bitmap);
  void coded_unpacked_linear_4bpp_to_bitmap(cPDAT       pdat,
                                            const PLUT &plut,
                                            const u8    pluta,
                                            Bitmap     &bitmap);
  void coded_unpacked_linear_6bpp_to_bitmap(cPDAT       pdat,
                                            const PLUT &plut,
                                            const u8    pluta,
                                            Bitmap     &bitmap,
                                            const u32   pixc      = 0x1F001F00,
                                            const u32   ccb_flags = 0);
  void coded_unpacked_linear_8bpp_to_bitmap(cPDAT       pdat,
                                            const PLUT &plut,
                                            const u32   pdv0,
                                            Bitmap     &bitmap,
                                            const u32   pdv1      = 0xFFFFFFFFu,
                                            const u32   ccb_flags = 0);
  void coded_unpacked_linear_16bpp_to_bitmap(cPDAT       pdat,
                                             const PLUT &plut,
                                             const u8    pluta,
                                             Bitmap     &bitmap,
                                             const u32   pixc      = 0x1F001F00,
                                             const u32   ccb_flags = 0);
}
