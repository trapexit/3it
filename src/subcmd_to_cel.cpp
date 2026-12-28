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

#include "byteswap.hpp"
#include "bytevec.hpp"
#include "ccb_flags.hpp"
#include "cel_control_chunk.hpp"
#include "cel_packer.hpp"
#include "cel_types.hpp"
#include "chunk_ids.hpp"
#include "chunk_sizes.hpp"
#include "clamp.hpp"
#include "convert.hpp"
#include "fp12_20.hpp"
#include "fp16_16.hpp"
#include "options.hpp"
#include "read_file.hpp"
#include "stbi.hpp"
#include "template.hpp"
#include "write_cel.hpp"

#include "fmt.hpp"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <limits>


namespace fs = std::filesystem;

namespace l
{
  static
  void
  modify_flag(const Options::Flag &flag_,
              const uint32_t       mask_,
              uint32_t            &flags)
  {
    if(flag_ == Options::Flag::SET)
      flags |= mask_;
    else if(flag_ == Options::Flag::UNSET)
      flags &= ~mask_;
  }

  static
  void
  modify_ccb_flags(const Options::CCBFlags &flags_,
                   CelControlChunk         &ccc_)
  {
    modify_flag(flags_.skip,CCB_SKIP,ccc_.ccb_Flags);
    modify_flag(flags_.last,CCB_LAST,ccc_.ccb_Flags);
    modify_flag(flags_.npabs,CCB_NPABS,ccc_.ccb_Flags);
    modify_flag(flags_.spabs,CCB_SPABS,ccc_.ccb_Flags);
    modify_flag(flags_.ppabs,CCB_PPABS,ccc_.ccb_Flags);
    modify_flag(flags_.ldsize,CCB_LDSIZE,ccc_.ccb_Flags);
    modify_flag(flags_.ldprs,CCB_LDPRS,ccc_.ccb_Flags);
    modify_flag(flags_.ldppmp,CCB_LDPPMP,ccc_.ccb_Flags);
    modify_flag(flags_.ldplut,CCB_LDPLUT,ccc_.ccb_Flags);
    modify_flag(flags_.ccbpre,CCB_CCBPRE,ccc_.ccb_Flags);
    modify_flag(flags_.yoxy,CCB_YOXY,ccc_.ccb_Flags);
    modify_flag(flags_.acsc,CCB_ACSC,ccc_.ccb_Flags);
    modify_flag(flags_.alsc,CCB_ALSC,ccc_.ccb_Flags);
    modify_flag(flags_.acw,CCB_ACW,ccc_.ccb_Flags);
    modify_flag(flags_.accw,CCB_ACCW,ccc_.ccb_Flags);
    modify_flag(flags_.twd,CCB_TWD,ccc_.ccb_Flags);
    modify_flag(flags_.lce,CCB_LCE,ccc_.ccb_Flags);
    modify_flag(flags_.ace,CCB_ACE,ccc_.ccb_Flags);
    modify_flag(flags_.maria,CCB_MARIA,ccc_.ccb_Flags);
    modify_flag(flags_.pxor,CCB_PXOR,ccc_.ccb_Flags);
    modify_flag(flags_.useav,CCB_USEAV,ccc_.ccb_Flags);
    modify_flag(flags_.packed,CCB_PACKED,ccc_.ccb_Flags);
    modify_flag(flags_.plutpos,CCB_PLUTPOS,ccc_.ccb_Flags);
    modify_flag(flags_.bgnd,CCB_BGND,ccc_.ccb_Flags);
    modify_flag(flags_.noblk,CCB_NOBLK,ccc_.ccb_Flags);
  }

  static
  void
  modify_pre0_flags(const Options::Pre0Flags &flags_,
                    CelControlChunk          &ccc_)
  {
    modify_flag(flags_.literal,PRE0_LITERAL,ccc_.ccb_PRE0);
    modify_flag(flags_.bgnd,PRE0_BGND,ccc_.ccb_PRE0);
    modify_flag(flags_.uncoded,PRE0_UNCODED,ccc_.ccb_PRE0);
    modify_flag(flags_.rep8,PRE0_REP8,ccc_.ccb_PRE0);
  }

  static
  uint32_t
  round_up(const uint32_t number_,
           const uint32_t multiple_)
  {
    return (((number_ + multiple_ - 1) / multiple_) * multiple_);
  }

  static
  void
  populate_ccc(const CelType   &celtype_,
               const int        w_,
               const int        h_,
               const uint32_t   custom_ppmpc_,
               CelControlChunk &ccc_)
  {
    ccc_.id          = CHUNK_CCB;
    ccc_.chunk_size  = sizeof(CelControlChunk);
    ccc_.ccb_version = 0x00000000;

    ccc_.ccb_Flags  = 0;
    ccc_.ccb_Flags |= CCB_LAST;
    ccc_.ccb_Flags |= CCB_LDSIZE;
    ccc_.ccb_Flags |= CCB_LDPRS;
    ccc_.ccb_Flags |= CCB_LDPPMP;
    ccc_.ccb_Flags |= CCB_CCBPRE;
    ccc_.ccb_Flags |= CCB_YOXY;
    ccc_.ccb_Flags |= CCB_ACSC;
    ccc_.ccb_Flags |= CCB_ALSC;
    ccc_.ccb_Flags |= CCB_ACW;
    ccc_.ccb_Flags |= CCB_ACCW;
    ccc_.ccb_Flags |= CCB_ACE;
    ccc_.ccb_Flags |= CCB_USEAV;
    ccc_.ccb_Flags |= CCB_BGND;
    if(celtype_.packed)
      ccc_.ccb_Flags |= CCB_PACKED;
    if(celtype_.coded)
      ccc_.ccb_Flags |= CCB_LDPLUT;

    ccc_.ccb_hdx = ONE_12_20;
    ccc_.ccb_vdy = ONE_16_16;

    ccc_.ccb_PPMPC = ((custom_ppmpc_ != 0) ? custom_ppmpc_ : PPMP_OPAQUE);

    ccc_.bpp(celtype_.bpp);
    if(!celtype_.coded)
      {
        ccc_.ccb_PRE0 |= PRE0_UNCODED;
        if(celtype_.bpp == 8)
          ccc_.ccb_PRE0 |= PRE0_REP8;
      }

    if(celtype_.lrform)
      ccc_.ccb_PRE0 |= (((h_/2) - PRE0_VCNT_PREFETCH) << PRE0_VCNT_SHIFT);
    else
      ccc_.ccb_PRE0 |= ((h_ - PRE0_VCNT_PREFETCH) << PRE0_VCNT_SHIFT);

    ccc_.ccb_PRE1 = ((w_ - PRE1_TLHPCNT_PREFETCH) & PRE1_TLHPCNT_MASK);
    if(celtype_.lrform)
      ccc_.ccb_PRE1 |= PRE1_LRFORM;
    ccc_.ccb_PRE1 |= PRE1_TLLSB_PDC0;

    switch(celtype_.bpp)
      {
      case 1:
      case 2:
      case 4:
      case 6:
        {
          int tmp;

          tmp = ((round_up(w_ * celtype_.bpp,32) / 32) - PRE1_WOFFSET_PREFETCH);
          tmp = clamp_int_to_zero(tmp);
          ccc_.ccb_PRE1 |= (tmp << PRE1_WOFFSET8_SHIFT);
        }
        break;
      case 8:
      case 16:
        {
          int tmp;

          tmp = ((round_up(w_ * celtype_.bpp,32) / 32) - PRE1_WOFFSET_PREFETCH);
          tmp = clamp_int_to_zero(tmp);
          ccc_.ccb_PRE1 |= (tmp << PRE1_WOFFSET10_SHIFT);
        }
        break;
      }

    ccc_.ccb_Width  = w_;
    ccc_.ccb_Height = h_;
  }

  static
  fs::path
  generate_filepath(const fs::path         src_filepath_,
                    const fs::path         dst_filepath_,
                    const Bitmap          &bitmap_,
                    const CelControlChunk &ccc_)
  {
    fs::path filepath;
    std::unordered_map<std::string,std::string> extra =
      {
        {"coded",(ccc_.coded() ? "coded" : "uncoded")},
        {"packed",(ccc_.packed() ? "packed" : "unpacked")},
        {"lrform",(ccc_.lrform() ? "lrform" : "linear")},
        {"_lrform",(ccc_.lrform() ? "_lrform" : "")},
        {"bpp",fmt::to_string(ccc_.bpp())},
        {"w",fmt::to_string(ccc_.ccb_Width)},
        {"h",fmt::to_string(ccc_.ccb_Height)},
        {"flags",fmt::format("{:08x}",ccc_.ccb_Flags)},
        {"pixc",fmt::format("{:08x}",ccc_.ccb_PPMPC)},
        {"rotation",fmt::to_string(bitmap_.get("rotation"))},
        {"_name",bitmap_.has("name") ? "_" + bitmap_.get("name") : ""},
        {"index",bitmap_.get("index","0")},
        {"_index",bitmap_.has("index") ? "_" + bitmap_.get("index") : ""}
      };

    filepath = resolve_path_template(src_filepath_,
                                     dst_filepath_,
                                     ".cel",
                                     extra);

    return filepath;
  }

  static
  void
  write_file(const fs::path        &filepath_,
             const Options::ToCEL  &opts_,
             const CelControlChunk &ccc_,
             const ByteVec         &pdat_,
             const PLUT            &plut_)
  {
    PLUT plut;

    if(opts_.write_plut == true)
      plut = plut_;

    WriteFile::cel(filepath_,ccc_,pdat_,plut);
    fmt::print(" - {}\n",filepath_);
  }

  static
  Bitmap
  crop_bitmap(const Bitmap &src_,
              const size_t  x0_,
              const size_t  y0_,
              const size_t  w_,
              const size_t  h_)
  {
    Bitmap dst(w_,h_);

    for(size_t y = 0; y < h_; ++y)
      for(size_t x = 0; x < w_; ++x)
        *dst.xy(x,y) = *src_.xy(x0_ + x,y0_ + y);

    dst.set("rotation",src_.get("rotation","0"));
    if(src_.has("external-palette"))
      dst.set("external-palette",src_.get("external-palette"));
    if(src_.has("name"))
      dst.set("name",src_.get("name"));
    if(src_.has("index"))
      dst.set("index",src_.get("index"));

    return dst;
  }

  static
  bool
  trim_transparent_margins(const Bitmap &src_,
                           Bitmap       &dst_,
                           int          &crop_x_,
                           int          &crop_y_)
  {
    size_t min_x = src_.w;
    size_t min_y = src_.h;
    size_t max_x = 0;
    size_t max_y = 0;
    bool found = false;

    for(size_t y = 0; y < src_.h; ++y)
      {
        for(size_t x = 0; x < src_.w; ++x)
          {
            if(src_.xy(x,y)->a == 0)
              continue;

            found = true;
            if(x < min_x) min_x = x;
            if(x > max_x) max_x = x;
            if(y < min_y) min_y = y;
            if(y > max_y) max_y = y;
          }
      }

    if(!found)
      {
        dst_ = l::crop_bitmap(src_,0,0,1,1);
        crop_x_ = 0;
        crop_y_ = 0;
        return false;
      }

    dst_ = l::crop_bitmap(src_,min_x,min_y,(max_x - min_x + 1),(max_y - min_y + 1));
    crop_x_ = static_cast<int>(min_x);
    crop_y_ = static_cast<int>(min_y);
    return true;
  }

  static
  bool
  same_rgb0555_or_alpha(const RGBA8888 *a_,
                        const RGBA8888 *b_)
  {
    if((a_->a == 0) || (b_->a == 0))
      return (a_->a == b_->a);

    return (RGBA8888Converter::to_rgb0555(a_) == RGBA8888Converter::to_rgb0555(b_));
  }

  static
  void
  collapse_uniform_scale(const Bitmap &src_,
                         Bitmap       &dst_,
                         int          &kx_,
                         int          &ky_)
  {
    std::vector<int> x_divs;
    std::vector<int> y_divs;

    for(int k = static_cast<int>(src_.w); k >= 1; --k)
      if((src_.w % k) == 0)
        x_divs.push_back(k);

    for(int k = static_cast<int>(src_.h); k >= 1; --k)
      if((src_.h % k) == 0)
        y_divs.push_back(k);

    kx_ = 1;
    for(const int k : x_divs)
      {
        if(k == 1)
          break;
        bool ok = true;
        for(size_t y = 0; (y < src_.h) && ok; ++y)
          {
            for(size_t bx = 0; (bx < src_.w) && ok; bx += k)
              {
                const RGBA8888 *ref = src_.xy(bx,y);
                for(int dx = 1; dx < k; ++dx)
                  {
                    if(!l::same_rgb0555_or_alpha(ref,src_.xy(bx + dx,y)))
                      {
                        ok = false;
                        break;
                      }
                  }
              }
          }
        if(ok)
          {
            kx_ = k;
            break;
          }
      }

    ky_ = 1;
    for(const int k : y_divs)
      {
        if(k == 1)
          break;
        bool ok = true;
        for(size_t by = 0; (by < src_.h) && ok; by += k)
          {
            for(size_t x = 0; (x < src_.w) && ok; ++x)
              {
                const RGBA8888 *ref = src_.xy(x,by);
                for(int dy = 1; dy < k; ++dy)
                  {
                    if(!l::same_rgb0555_or_alpha(ref,src_.xy(x,by + dy)))
                      {
                        ok = false;
                        break;
                      }
                  }
              }
          }
        if(ok)
          {
            ky_ = k;
            break;
          }
      }

    if((kx_ == 1) && (ky_ == 1))
      {
        dst_ = src_;
        return;
      }

    const size_t nw = (src_.w / kx_);
    const size_t nh = (src_.h / ky_);
    Bitmap out(nw,nh);
    for(size_t y = 0; y < nh; ++y)
      for(size_t x = 0; x < nw; ++x)
        *out.xy(x,y) = *src_.xy(x * kx_,y * ky_);

    out.set("rotation",src_.get("rotation","0"));
    if(src_.has("external-palette"))
      out.set("external-palette",src_.get("external-palette"));
    if(src_.has("name"))
      out.set("name",src_.get("name"));
    if(src_.has("index"))
      out.set("index",src_.get("index"));

    dst_ = out;
  }

  static
  Bitmap
  flip_bitmap_vertical(const Bitmap &src_)
  {
    Bitmap dst(src_.w,src_.h);

    for(size_t y = 0; y < src_.h; ++y)
      for(size_t x = 0; x < src_.w; ++x)
        *dst.xy(x,y) = *src_.xy(x,src_.h - 1 - y);

    dst.set("rotation","0");
    if(src_.has("external-palette"))
      dst.set("external-palette",src_.get("external-palette"));
    if(src_.has("name"))
      dst.set("name",src_.get("name"));
    if(src_.has("index"))
      dst.set("index",src_.get("index"));

    return dst;
  }

  static
  void
  apply_transform(CelControlChunk &ccc_,
                  const int        orig_w_,
                  const int        orig_h_,
                  const int        crop_x_,
                  const int        crop_y_,
                  const int        kx_,
                  const int        ky_,
                  const int        rotation_,
                  const bool       vflip_,
                  const bool       auto_transform_)
  {
    if(!auto_transform_)
      {
        const bool swap_axes = ((rotation_ == 90) || (rotation_ == 270));
        ccc_.ccb_X   = (crop_x_ << 16);
        ccc_.ccb_Y   = (crop_y_ << 16);
        ccc_.ccb_hdx = ((swap_axes ? ky_ : kx_) * ONE_12_20);
        ccc_.ccb_hdy = 0;
        ccc_.ccb_vdx = 0;
        ccc_.ccb_vdy = ((swap_axes ? kx_ : ky_) * ONE_16_16);
        return;
      }

    switch(rotation_)
      {
      case 90:
        ccc_.ccb_X   = (crop_x_ << 16);
        ccc_.ccb_Y   = ((crop_y_ + orig_h_) << 16);
        ccc_.ccb_hdx = 0;
        ccc_.ccb_hdy = (-ky_ * ONE_12_20);
        ccc_.ccb_vdx = (kx_ * ONE_16_16);
        ccc_.ccb_vdy = 0;
        break;
      case 180:
        ccc_.ccb_X   = ((crop_x_ + orig_w_) << 16);
        ccc_.ccb_Y   = ((crop_y_ + orig_h_) << 16);
        ccc_.ccb_hdx = (-kx_ * ONE_12_20);
        ccc_.ccb_hdy = 0;
        ccc_.ccb_vdx = 0;
        ccc_.ccb_vdy = (-ky_ * ONE_16_16);
        break;
      case 270:
        ccc_.ccb_X   = ((crop_x_ + orig_w_) << 16);
        ccc_.ccb_Y   = (crop_y_ << 16);
        ccc_.ccb_hdx = 0;
        ccc_.ccb_hdy = (ky_ * ONE_12_20);
        ccc_.ccb_vdx = (-kx_ * ONE_16_16);
        ccc_.ccb_vdy = 0;
        break;
      default:
        ccc_.ccb_X   = (crop_x_ << 16);
        ccc_.ccb_Y   = (crop_y_ << 16);
        ccc_.ccb_hdx = (kx_ * ONE_12_20);
        ccc_.ccb_hdy = 0;
        ccc_.ccb_vdx = 0;
        ccc_.ccb_vdy = (ky_ * ONE_16_16);
        break;
      }

    if(vflip_)
      {
        ccc_.ccb_Y   = (((2 * crop_y_) + orig_h_) << 16) - ccc_.ccb_Y;
        ccc_.ccb_hdy = -ccc_.ccb_hdy;
        ccc_.ccb_vdy = -ccc_.ccb_vdy;
      }
  }

  static
  size_t
  candidate_total_size(const CelType &celtype_,
                       const ByteVec &pdat_,
                       const PLUT    &plut_,
                       const bool     write_plut_)
  {
    size_t size = pdat_.size();

    if(write_plut_ && celtype_.coded && !plut_.empty())
      {
        const size_t plut_entries =
          std::max<size_t>(plut_.size(),plut_.min_size(celtype_.bpp));
        size += (CHUNK_HDR_SIZE +
                 CHUNK_PLUT_SIZE_SIZE +
                 (plut_entries * CHUNK_PLUT_VAL_SIZE));
      }

    return size;
  }

  static
  bool
  has_opaque_black(const Bitmap &bitmap_)
  {
    for(size_t y = 0; y < bitmap_.h; ++y)
      for(size_t x = 0; x < bitmap_.w; ++x)
        {
          const RGBA8888 *p = bitmap_.xy(x,y);
          if((p->a != 0) && (RGBA8888Converter::to_rgb0555(p) == 0))
            return true;
        }
    return false;
  }

  static
  uint64_t
  count_transparent_pixels(const Bitmap &bitmap_)
  {
    uint64_t c = 0;
    for(size_t y = 0; y < bitmap_.h; ++y)
      for(size_t x = 0; x < bitmap_.w; ++x)
        if(bitmap_.xy(x,y)->a == 0)
          ++c;
    return c;
  }

  static
  uint64_t
  candidate_speed_cost(const CelType  &celtype_,
                       const ByteVec  &pdat_,
                       const PLUT     &plut_,
                       const uint32_t  h_,
                       const uint64_t  transparent_px_,
                       const bool      zero_transparency_,
                       const bool      write_plut_)
  {
    uint64_t cost = 0;

    if(celtype_.packed)
      cost = CelPacker::estimate_madam_cost(pdat_,celtype_.bpp,h_,zero_transparency_);
    else
      cost = ((static_cast<uint64_t>(pdat_.size()) / 4ULL) * 125ULL +
              (zero_transparency_ ? (transparent_px_ * 22ULL) : 0ULL));

    if(write_plut_ && celtype_.coded && !plut_.empty())
      {
        const uint64_t plut_words = ((plut_.min_size(celtype_.bpp) + 1u) / 2u);
        cost += (plut_words * 125ULL);
      }

    return cost;
  }

  static
  bool
  find_smallest_regular(Bitmap  &bitmap_,
                        CelType &celtype_,
                        PLUT    &plut_,
                        ByteVec &pdat_,
                        const bool allow_zero_transparency_,
                        const bool write_plut_,
                        const bool allow_lossy_,
                        const bool prefer_speed_,
                        const bool allow_dual_pmode_,
                        uint32_t  &custom_ppmpc_)
  {
    CelType  tmp_celtype;
    PLUT     tmp_plut;
    ByteVec  tmp_pdat;
    PLUT     best_plut;
    ByteVec  best_pdat;
    CelType  best_celtype;
    Bitmap   best_bitmap;
    uint64_t best_metric = std::numeric_limits<uint64_t>::max();
    bool     tmp_zero_transparency;
    bool     best_zero_transparency = false;
    uint32_t tmp_ppmpc = 0;
    uint32_t best_ppmpc = 0;
    const bool has_transparent = bitmap_.has_transparent();
    const uint64_t transparent_px = (has_transparent ? l::count_transparent_pixels(bitmap_) : 0ULL);
    const bool rgb332_lossless = convert::is_lossless_rgb332_rep8(bitmap_);
    std::array<bool,2>    packeds   = {false, true};
    std::array<bool,2>    codeds    = {false, true};
    std::array<uint8_t,6> bpps      = {1,2,4,6,8,16};

    best_celtype = tmp_celtype = celtype_;
    best_plut    = tmp_plut    = plut_;
    best_pdat    = tmp_pdat    = pdat_;
    best_bitmap  = bitmap_;

    for(const auto bpp : bpps)
      {
        for(const auto packed : packeds)
          {
            for(const auto coded : codeds)
              {
                if((bpp == 8) && !coded && !allow_lossy_ && !rgb332_lossless)
                  continue;

                tmp_celtype.bpp    = bpp;
                tmp_celtype.lrform = false;
                tmp_celtype.packed = packed;
                tmp_celtype.coded  = coded;
                tmp_ppmpc          = 0;
                try
                  {
                    tmp_zero_transparency = convert::bitmap_to_cel(bitmap_,
                                                                   tmp_celtype,
                                                                   tmp_pdat,
                                                                   tmp_plut,
                                                                   allow_zero_transparency_,
                                                                   prefer_speed_,
                                                                   &tmp_ppmpc,
                                                                   false,
                                                                   allow_dual_pmode_);
                  }
                catch(...)
                  {
                    continue;
                  }

                if(!packed && has_transparent && !tmp_zero_transparency)
                  continue;

                const uint64_t tmp_metric =
                  (prefer_speed_ ?
                   l::candidate_speed_cost(tmp_celtype,tmp_pdat,tmp_plut,bitmap_.h,transparent_px,tmp_zero_transparency,write_plut_) :
                   static_cast<uint64_t>(l::candidate_total_size(tmp_celtype,tmp_pdat,tmp_plut,write_plut_)));

                if(!best_pdat.empty() && (tmp_metric >= best_metric))
                  continue;

                best_celtype = tmp_celtype;
                best_pdat    = tmp_pdat;
                best_plut    = tmp_plut;
                best_bitmap  = bitmap_;
                best_metric  = tmp_metric;
                best_zero_transparency = tmp_zero_transparency;
                best_ppmpc   = tmp_ppmpc;
              }
          }
      }

    if(!best_pdat.empty() && best_celtype.packed)
      best_zero_transparency = convert::bitmap_to_cel(best_bitmap,
                                                      best_celtype,
                                                      best_pdat,
                                                      best_plut,
                                                      allow_zero_transparency_,
                                                      prefer_speed_,
                                                      &best_ppmpc,
                                                      true,
                                                      allow_dual_pmode_);

    celtype_      = best_celtype;
    plut_         = best_plut;
    pdat_         = best_pdat;
    bitmap_       = best_bitmap;
    custom_ppmpc_ = best_ppmpc;
    return best_zero_transparency;
  }

  static
  bool
  find_smallest_rotation(Bitmap  &bitmap_,
                         CelType &celtype_,
                         PLUT    &plut_,
                         ByteVec &pdat_,
                         const bool allow_zero_transparency_,
                         const bool write_plut_,
                         const bool allow_lossy_,
                         const bool prefer_speed_,
                         const bool allow_dual_pmode_,
                         const bool allow_vflip_,
                         uint32_t  &custom_ppmpc_,
                         bool      &used_vflip_)
  {
    CelType  tmp_celtype;
    PLUT     tmp_plut;
    ByteVec  tmp_pdat;
    PLUT     best_plut;
    ByteVec  best_pdat;
    CelType  best_celtype;
    Bitmap   best_bitmap;
    uint64_t best_metric = std::numeric_limits<uint64_t>::max();
    bool     tmp_zero_transparency;
    bool     best_zero_transparency = false;
    uint32_t tmp_ppmpc = 0;
    uint32_t best_ppmpc = 0;
    bool     best_vflip = false;
    const bool has_transparent = bitmap_.has_transparent();
    const uint64_t transparent_px = (has_transparent ? l::count_transparent_pixels(bitmap_) : 0ULL);
    const bool rgb332_lossless = convert::is_lossless_rgb332_rep8(bitmap_);
    std::array<int,4>     rotations = {0,90,180,270};
    std::array<bool,2>    packeds   = {false, true};
    std::array<bool,2>    codeds    = {false, true};
    std::array<uint8_t,6> bpps      = {1,2,4,6,8,16};
    const int max_flip = (allow_vflip_ ? 2 : 1);

    best_celtype = tmp_celtype = celtype_;
    best_plut    = tmp_plut    = plut_;
    best_pdat    = tmp_pdat    = pdat_;
    best_bitmap  = bitmap_;

    const Bitmap orig_bitmap = bitmap_;

    for(int flip = 0; flip < max_flip; ++flip)
      {
        Bitmap work = ((flip == 0) ? orig_bitmap : l::flip_bitmap_vertical(orig_bitmap));

        for(auto rotation : rotations)
          {
            work.rotate_to(rotation);

            for(const auto bpp : bpps)
              {
                for(const auto packed : packeds)
                  {
                    for(const auto coded : codeds)
                      {
                        if((bpp == 8) && !coded && !allow_lossy_ && !rgb332_lossless)
                          continue;

                        tmp_celtype.bpp    = bpp;
                        tmp_celtype.lrform = false;
                        tmp_celtype.packed = packed;
                        tmp_celtype.coded  = coded;
                        tmp_ppmpc          = 0;
                        try
                          {
                            tmp_zero_transparency = convert::bitmap_to_cel(work,
                                                                           tmp_celtype,
                                                                           tmp_pdat,
                                                                           tmp_plut,
                                                                           allow_zero_transparency_,
                                                                           prefer_speed_,
                                                                           &tmp_ppmpc,
                                                                           false,
                                                                           allow_dual_pmode_);
                          }
                        catch(...)
                          {
                            continue;
                          }

                        if(!packed && has_transparent && !tmp_zero_transparency)
                          continue;

                        const uint64_t tmp_metric =
                          (prefer_speed_ ?
                           l::candidate_speed_cost(tmp_celtype,tmp_pdat,tmp_plut,work.h,transparent_px,tmp_zero_transparency,write_plut_) :
                           static_cast<uint64_t>(l::candidate_total_size(tmp_celtype,tmp_pdat,tmp_plut,write_plut_)));

                        if(!best_pdat.empty() && (tmp_metric >= best_metric))
                          continue;

                        best_celtype = tmp_celtype;
                        best_pdat    = tmp_pdat;
                        best_plut    = tmp_plut;
                        best_bitmap  = work;
                        best_metric  = tmp_metric;
                        best_zero_transparency = tmp_zero_transparency;
                        best_ppmpc   = tmp_ppmpc;
                        best_vflip   = (flip != 0);
                      }
                  }
              }
          }
      }

    if(!best_pdat.empty() && best_celtype.packed)
      best_zero_transparency = convert::bitmap_to_cel(best_bitmap,
                                                      best_celtype,
                                                      best_pdat,
                                                      best_plut,
                                                      allow_zero_transparency_,
                                                      prefer_speed_,
                                                      &best_ppmpc,
                                                      true,
                                                      allow_dual_pmode_);

    celtype_      = best_celtype;
    plut_         = best_plut;
    pdat_         = best_pdat;
    bitmap_       = best_bitmap;
    custom_ppmpc_ = best_ppmpc;
    used_vflip_   = best_vflip;
    return best_zero_transparency;
  }

  static
  void
  convert(const fs::path       &filepath_,
          const Options::ToCEL &opts_,
          Bitmap               &bitmap_)
  {
    PLUT plut;
    ByteVec pdat;
    CelType celtype;
    CelControlChunk ccc;
    fs::path filepath;
    bool zero_transparency;
    uint32_t custom_ppmpc = 0;
    bool used_vflip = false;
    int crop_x = 0;
    int crop_y = 0;
    int kx = 1;
    int ky = 1;
    const bool prefer_speed = (opts_.optimize == "speed");
    const bool allow_zero_transparency =
      ((opts_.ccb_flags.bgnd != Options::Flag::SET) &&
       (opts_.pre0_flags.bgnd != Options::Flag::SET));

    if(opts_.trim)
      l::trim_transparent_margins(bitmap_,bitmap_,crop_x,crop_y);

    if(opts_.collapse_scale)
      l::collapse_uniform_scale(bitmap_,bitmap_,kx,ky);

    const int orig_w = static_cast<int>(bitmap_.w) * kx;
    const int orig_h = static_cast<int>(bitmap_.h) * ky;
    const bool has_black = l::has_opaque_black(bitmap_);

    celtype.bpp    = opts_.bpp;
    celtype.coded  = opts_.coded;
    celtype.lrform = opts_.lrform;
    celtype.packed = opts_.packed;

    if(opts_.find_smallest.empty())
      {
        bitmap_.rotate_to(opts_.rotation);
        if(opts_.lrform && (bitmap_.h & 0x1))
          {
            bitmap_.h--;
            fmt::print(" - WARNING - LRFORM needs to be an even number of vertical lines"
                       ": truncating from {} to {} lines\n",
                       bitmap_.h + 1,
                       bitmap_.h);
          }

        zero_transparency = convert::bitmap_to_cel(bitmap_,
                                                   celtype,
                                                   pdat,
                                                   plut,
                                                   allow_zero_transparency,
                                                   prefer_speed,
                                                   &custom_ppmpc,
                                                   true,
                                                   opts_.dual_pmode);
      }
    else if(opts_.find_smallest == "regular")
      zero_transparency = l::find_smallest_regular(bitmap_,
                                                   celtype,
                                                   plut,
                                                   pdat,
                                                   allow_zero_transparency,
                                                   opts_.write_plut,
                                                   opts_.allow_lossy,
                                                   prefer_speed,
                                                   opts_.dual_pmode,
                                                   custom_ppmpc);
    else if(opts_.find_smallest == "rotation")
      zero_transparency = l::find_smallest_rotation(bitmap_,
                                                    celtype,
                                                    plut,
                                                    pdat,
                                                    allow_zero_transparency,
                                                    opts_.write_plut,
                                                    opts_.allow_lossy,
                                                    prefer_speed,
                                                    opts_.dual_pmode,
                                                    (opts_.allow_vflip && opts_.auto_transform),
                                                    custom_ppmpc,
                                                    used_vflip);
    else
      throw std::runtime_error("Unknown request");

    if(pdat.empty())
      return;

    int rot = 0;
    sscanf(bitmap_.get("rotation","0").c_str(),"%d",&rot);

    l::populate_ccc(celtype,bitmap_.w,bitmap_.h,custom_ppmpc,ccc);
    if((custom_ppmpc != 0) && has_black && (opts_.ccb_flags.noblk == Options::Flag::DEFAULT))
      ccc.ccb_Flags |= CCB_NOBLK;

    l::apply_transform(ccc,
                       orig_w,
                       orig_h,
                       crop_x,
                       crop_y,
                       kx,
                       ky,
                       rot,
                       used_vflip,
                       opts_.auto_transform);

    l::modify_ccb_flags(opts_.ccb_flags,ccc);
    l::modify_pre0_flags(opts_.pre0_flags,ccc);
    if(zero_transparency)
      {
        ccc.ccb_Flags &= ~CCB_BGND;
        ccc.ccb_PRE0  &= ~PRE0_BGND;
      }

    filepath = l::generate_filepath(filepath_,
                                    opts_.output_path,
                                    bitmap_,
                                    ccc);

    l::write_file(filepath,opts_,ccc,pdat,plut);
  }

  static
  void
  generate_all_cel_types(const fs::path       &filepath_,
                         const Options::ToCEL &opts_,
                         const BitmapVec      &bitmaps_)
  {
    Options::ToCEL opts;
    std::string filepath_template;

    std::array<bool,2>    packeds   = {false, true};
    std::array<bool,2>    codeds    = {false, true};
    std::array<uint8_t,6> bpps      = {1,2,4,6,8,16};

    opts = opts_;
    filepath_template = "{filepath}_{coded}_{packed}_{bpp}bpp{_index}{ext}";
    opts.output_path = filepath_template;
    for(auto bitmap : bitmaps_)
      {
        for(const auto bpp : bpps)
          {
            for(const auto packed : packeds)
              {
                for(const auto coded : codeds)
                  {
                    opts.bpp    = bpp;
                    opts.coded  = coded;
                    opts.lrform = false;
                    opts.packed = packed;

                    try
                      {
                        l::convert(filepath_,opts,bitmap);
                      }
                    catch(const std::runtime_error &e_)
                      {

                      }
                  }
              }
          }
      }
  }

  static
  void
  to_cel(const fs::path       &filepath_,
         const Options::ToCEL &opts_)
  {
    ByteVec data;
    BitmapVec bitmaps;

    ReadFile::read(filepath_,data);
    if(data.empty())
      throw fmt::exception("file empty");

    convert::to_bitmap(data,bitmaps);
    if(bitmaps.empty())
      throw fmt::exception("failed to convert");

    for(auto &bitmap : bitmaps)
      {
        if(!opts_.external_palette.empty())
          bitmap.set("external-palette",opts_.external_palette.string());

        bitmap.replace_color(opts_.transparent,0x00000000);
      }

    if(opts_.generate_all)
      return generate_all_cel_types(filepath_,opts_,bitmaps);

    for(auto &bitmap : bitmaps)
      l::convert(filepath_,opts_,bitmap);
  }

  static
  bool
  same_extension(const fs::path       &filepath_,
                 const Options::ToCEL &opts_)
  {
    if(opts_.ignore_target_ext == false)
      return false;
    if(filepath_.has_extension() == false)
      return false;

    return (filepath_.extension() == ".cel");
  }

  static
  void
  handle_file(const fs::path       &filepath_,
              const Options::ToCEL &opts_)
  {
    fmt::print("{}:\n",filepath_);

    if(l::same_extension(filepath_,opts_))
      {
        fmt::print(" - INFO - skipping file with target extension\n");
        return;
      }

    try
      {
        l::to_cel(filepath_,opts_);
      }
    catch(const std::system_error &e_)
      {
        fmt::print(" - ERROR - {} - {} ({})\n",filepath_,e_.what(),e_.code().message());
      }
    catch(const std::runtime_error &e_)
      {
        fmt::print(" - ERROR - {} - {}\n",filepath_,e_.what());
      }
  }

  std::vector<fs::path>
  get_filepaths(const Options::PathVec &filepaths_)
  {
    std::vector<fs::path> rv;

    for(const auto &filepath : filepaths_)
      {
        fs::directory_entry de(filepath);

        if(de.is_regular_file())
          rv.emplace_back(de.path());
        else if(de.is_directory())
          {
            auto diriter = fs::recursive_directory_iterator(filepath);

            for(const fs::directory_entry &de : diriter)
              {
                if(de.is_regular_file())
                  rv.emplace_back(de.path());
              }
          }
      }

    return rv;
  }
}

namespace SubCmd
{
  void
  to_cel(const Options::ToCEL &opts_)
  {
    Options::PathVec filepaths;

    filepaths = l::get_filepaths(opts_.filepaths);

    for(const auto &filepath : filepaths)
      l::handle_file(filepath,opts_);
  }
}
