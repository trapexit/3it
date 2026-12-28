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
#include <bitset>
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
          const int row_bits = (celtype_.lrform ? (w_ * celtype_.bpp * 2) : (w_ * celtype_.bpp));

          tmp = ((round_up(row_bits,32) / 32) - PRE1_WOFFSET_PREFETCH);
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
  size_t
  entries_file_size(const std::vector<WriteFile::CelEntry> &entries_,
                    const bool                              write_plut_)
  {
    size_t total = 0;

    for(const auto &e : entries_)
      {
        const size_t pre_bytes =
          (e.ccc.ccbpre() ? 0 : (e.ccc.packed() ? 4 : 8));
        total += sizeof(CelControlChunk);
        total += (CHUNK_HDR_SIZE + pre_bytes + e.pdat.size());
        if(write_plut_ &&
           e.ccc.coded() &&
           (e.ccc.ccb_Flags & CCB_LDPLUT) &&
           !e.plut.empty())
          {
            const size_t plut_entries =
              std::max<size_t>(e.plut.size(),e.plut.min_size(e.ccc.bpp()));
            total += (CHUNK_HDR_SIZE +
                      CHUNK_PLUT_SIZE_SIZE +
                      (plut_entries * CHUNK_PLUT_VAL_SIZE));
          }
      }

    return total;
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
  uint64_t
  entries_speed_cost(const std::vector<WriteFile::CelEntry> &entries_,
                     const bool                              write_plut_)
  {
    uint64_t total = 0;

    for(const auto &e : entries_)
      {
        const bool zt = !e.ccc.bgnd();
        uint64_t c = 0;
        if(e.ccc.packed())
          c = CelPacker::estimate_madam_cost(e.pdat,e.ccc.bpp(),e.ccc.ccb_Height,zt);
        else
          c = ((static_cast<uint64_t>(e.pdat.size()) / 4ULL) * 125ULL +
               (zt ? (e.transparent_px * 22ULL) : 0ULL));

        if(write_plut_ &&
           e.ccc.coded() &&
           (e.ccc.ccb_Flags & CCB_LDPLUT) &&
           !e.plut.empty())
          c += (((e.plut.min_size(e.ccc.bpp()) + 1u) / 2u) * 125ULL);

        // Destination bounding-box fill/traversal cost + per-CCB setup (calibrated to B4 HUD 2.79x speedup).
        const uint64_t bbox_px =
          ((e.rendered_px != 0) ?
           e.rendered_px :
           (static_cast<uint64_t>(e.ccc.ccb_Width) *
            static_cast<uint64_t>(e.ccc.ccb_Height)));
        total += (c + (bbox_px * 8ULL) + 1000ULL);
      }

    return total;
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
  bool
  build_single_entry(const Options::ToCEL &opts_,
                     const Bitmap         &src_bitmap_,
                     const int             base_x_,
                     const int             base_y_,
                     WriteFile::CelEntry  &entry_,
                     const int             extra_kx_ = 1,
                     const int             extra_ky_ = 1)
  {
    Bitmap bitmap = src_bitmap_;
    CelType celtype;
    bool zero_transparency = false;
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

    if(opts_.trim && (extra_kx_ == 1) && (extra_ky_ == 1))
      l::trim_transparent_margins(bitmap,bitmap,crop_x,crop_y);

    if(opts_.collapse_scale)
      l::collapse_uniform_scale(bitmap,bitmap,kx,ky);

    kx *= extra_kx_;
    ky *= extra_ky_;

    const int orig_w = static_cast<int>(bitmap.w) * kx;
    const int orig_h = static_cast<int>(bitmap.h) * ky;
    const bool has_black = l::has_opaque_black(bitmap);

    celtype.bpp    = opts_.bpp;
    celtype.coded  = opts_.coded;
    celtype.lrform = opts_.lrform;
    celtype.packed = opts_.packed;

    if(opts_.find_smallest.empty())
      {
        bitmap.rotate_to(opts_.rotation);
        if(opts_.lrform && (bitmap.h & 0x1))
          {
            bitmap.h--;
            fmt::print(" - WARNING - LRFORM needs to be an even number of vertical lines"
                       ": truncating from {} to {} lines\n",
                       bitmap.h + 1,
                       bitmap.h);
          }

        zero_transparency = convert::bitmap_to_cel(bitmap,
                                                   celtype,
                                                   entry_.pdat,
                                                   entry_.plut,
                                                   allow_zero_transparency,
                                                   prefer_speed,
                                                   &custom_ppmpc,
                                                   true,
                                                   opts_.dual_pmode);
      }
    else if(opts_.find_smallest == "regular")
      zero_transparency = l::find_smallest_regular(bitmap,
                                                   celtype,
                                                   entry_.plut,
                                                   entry_.pdat,
                                                   allow_zero_transparency,
                                                   opts_.write_plut,
                                                   opts_.allow_lossy,
                                                   prefer_speed,
                                                   opts_.dual_pmode,
                                                   custom_ppmpc);
    else if(opts_.find_smallest == "rotation")
      zero_transparency = l::find_smallest_rotation(bitmap,
                                                    celtype,
                                                    entry_.plut,
                                                    entry_.pdat,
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

    if(entry_.pdat.empty())
      return false;

    int rot = 0;
    sscanf(bitmap.get("rotation","0").c_str(),"%d",&rot);
    entry_.rotation       = rot;
    entry_.transparent_px = l::count_transparent_pixels(bitmap);
    entry_.rendered_px    = (static_cast<uint64_t>(orig_w) *
                             static_cast<uint64_t>(orig_h));

    l::populate_ccc(celtype,bitmap.w,bitmap.h,custom_ppmpc,entry_.ccc);
    if((custom_ppmpc != 0) && has_black && (opts_.ccb_flags.noblk == Options::Flag::DEFAULT))
      entry_.ccc.ccb_Flags |= CCB_NOBLK;

    l::apply_transform(entry_.ccc,
                       orig_w,
                       orig_h,
                       base_x_ + crop_x,
                       base_y_ + crop_y,
                       kx,
                       ky,
                       rot,
                       used_vflip,
                       opts_.auto_transform);

    l::modify_ccb_flags(opts_.ccb_flags,entry_.ccc);
    l::modify_pre0_flags(opts_.pre0_flags,entry_.ccc);
    if(zero_transparency)
      {
        entry_.ccc.ccb_Flags &= ~CCB_BGND;
        entry_.ccc.ccb_PRE0  &= ~PRE0_BGND;
      }

    return true;
  }

  static
  size_t
  hw_plut_dma_entries(const int bpp_)
  {
    if(bpp_ <= 2) return 8;
    if(bpp_ == 4) return 16;
    return 32;
  }

  static
  size_t
  bpp_slot_alignment(const int bpp_)
  {
    switch(bpp_)
      {
      case 1: return 2;
      case 2: return 4;
      case 4: return 16;
      default: return 32;
      }
  }

  static
  void
  finalize_multi_entries(std::vector<WriteFile::CelEntry> &entries_,
                         const bool                        write_plut_,
                         const bool                        pack_pluts_)
  {
    if(entries_.empty())
      return;

    bool has_host = false;
    size_t host_idx = 0;
    size_t host_cap = 0;
    size_t host_used = 0;

    for(size_t i = 0; i < entries_.size(); ++i)
      {
        auto &e = entries_[i];
        if(!write_plut_)
          e.plut.clear();

        if(!e.ccc.coded() || e.plut.empty())
          {
            has_host = false;
            continue;
          }

        const int bpp = e.ccc.bpp();
        if(has_host)
          {
            auto &host = entries_[host_idx];
            // 1. Exact duplicate PLUT reuse at PLUTA=0 when size fits in host's DMA window.
            if((e.plut.size() <= host.plut.size()) &&
               (e.plut.size() <= host_cap) &&
               std::equal(e.plut.begin(),e.plut.end(),host.plut.begin()))
              {
                e.ccc.ccb_Flags &= ~(CCB_LDPLUT | CCB_PLUTA_MASK);
                e.plut.clear();
                continue;
              }

            // 2. Optional hardware-safe PLUT bank packing via CCB_PLUTA (respects LDPLUT DMA width).
            if(pack_pluts_ && (bpp <= 4) && e.ccc.bgnd())
              {
                const size_t align = l::bpp_slot_alignment(bpp);
                const size_t base = (((host_used + align - 1) / align) * align);
                if((base + e.plut.size()) <= host_cap)
                  {
                    if(host.plut.size() < (base + e.plut.size()))
                      host.plut.resize(base + e.plut.size(),0);
                    for(size_t k = 0; k < e.plut.size(); ++k)
                      host.plut[base + k] = e.plut[k];
                    host_used = (base + e.plut.size());

                    e.ccc.ccb_Flags &= ~(CCB_LDPLUT | CCB_PLUTA_MASK);
                    e.ccc.ccb_Flags |= static_cast<uint32_t>((base >> 1) & CCB_PLUTA_MASK);
                    e.plut.clear();
                    continue;
                  }
              }
          }

        has_host = true;
        host_idx = i;
        host_cap = l::hw_plut_dma_entries(bpp);
        host_used = e.plut.size();
      }

    for(size_t i = 0; i + 1 < entries_.size(); ++i)
      entries_[i].ccc.ccb_Flags &= ~CCB_LAST;
    entries_.back().ccc.ccb_Flags |= CCB_LAST;
  }

  struct RectBox
  {
    size_t x0, y0, x1, y1;
  };

  static
  bool
  trim_rect_box(const Bitmap &bitmap_,
                const RectBox &in_,
                RectBox       &out_,
                size_t        &opaque_out_)
  {
    size_t min_x = in_.x1;
    size_t min_y = in_.y1;
    size_t max_x = in_.x0;
    size_t max_y = in_.y0;
    size_t opaque = 0;

    for(size_t y = in_.y0; y < in_.y1; ++y)
      {
        for(size_t x = in_.x0; x < in_.x1; ++x)
          {
            if(bitmap_.xy(x,y)->a != 0)
              {
                ++opaque;
                if(x < min_x) min_x = x;
                if(x > max_x) max_x = x;
                if(y < min_y) min_y = y;
                if(y > max_y) max_y = y;
              }
          }
      }

    opaque_out_ = opaque;
    if(opaque == 0)
      return false;

    out_ = {min_x, min_y, max_x + 1, max_y + 1};
    return true;
  }

  static
  void
  split_sparse_rect(const Bitmap         &bitmap_,
                    const RectBox        &box_,
                    const int             depth_,
                    std::vector<RectBox> &out_)
  {
    static constexpr size_t MIN_GAP = 6;
    static constexpr size_t MAX_PIECES = 12;
    RectBox tr;
    size_t opaque = 0;

    if(!l::trim_rect_box(bitmap_,box_,tr,opaque))
      return;

    const size_t w = (tr.x1 - tr.x0);
    const size_t h = (tr.y1 - tr.y0);
    if((depth_ >= 4) || (out_.size() >= MAX_PIECES))
      {
        out_.push_back(tr);
        return;
      }

    // 1. Find widest horizontal empty-row gap and vertical empty-column gap.
    size_t best_hgap = 0, best_hcut = 0;
    {
      size_t run = 0;
      for(size_t y = tr.y0; y < tr.y1; ++y)
        {
          bool empty = true;
          for(size_t x = tr.x0; x < tr.x1; ++x)
            if(bitmap_.xy(x,y)->a != 0) { empty = false; break; }
          if(empty)
            {
              ++run;
            }
          else
            {
              if(run > best_hgap) { best_hgap = run; best_hcut = y; }
              run = 0;
            }
        }
    }

    size_t best_vgap = 0, best_vcut = 0;
    {
      size_t run = 0;
      for(size_t x = tr.x0; x < tr.x1; ++x)
        {
          bool empty = true;
          for(size_t y = tr.y0; y < tr.y1; ++y)
            if(bitmap_.xy(x,y)->a != 0) { empty = false; break; }
          if(empty)
            {
              ++run;
            }
          else
            {
              if(run > best_vgap) { best_vgap = run; best_vcut = x; }
              run = 0;
            }
        }
    }

    if((best_hgap >= MIN_GAP) || (best_vgap >= MIN_GAP))
      {
        if((best_hgap * w) >= (best_vgap * h))
          {
            l::split_sparse_rect(bitmap_,{tr.x0,tr.y0,tr.x1,best_hcut - best_hgap},depth_ + 1,out_);
            l::split_sparse_rect(bitmap_,{tr.x0,best_hcut,tr.x1,tr.y1},depth_ + 1,out_);
          }
        else
          {
            l::split_sparse_rect(bitmap_,{tr.x0,tr.y0,best_vcut - best_vgap,tr.y1},depth_ + 1,out_);
            l::split_sparse_rect(bitmap_,{best_vcut,tr.y0,tr.x1,tr.y1},depth_ + 1,out_);
          }
        return;
      }

    // 2. Hollow interior detection (e.g., HUD frame / L-shape):
    // If fill ratio < 60%, check if isolating rows with a large interior transparent hole
    // lets the middle split vertically (or columns with a large vertical hole split horizontally).
    if((w >= 16) && (h >= 16) && ((opaque * 100) < (w * h * 60)))
      {
        size_t first_hollow_y = tr.y1;
        size_t last_hollow_y = tr.y0;
        for(size_t y = tr.y0; y < tr.y1; ++y)
          {
            size_t max_tr = 0, cur_tr = 0;
            for(size_t x = tr.x0; x < tr.x1; ++x)
              {
                if(bitmap_.xy(x,y)->a == 0) { if(++cur_tr > max_tr) max_tr = cur_tr; }
                else cur_tr = 0;
              }
            if(max_tr >= (w / 2))
              {
                if(y < first_hollow_y) first_hollow_y = y;
                if(y >= last_hollow_y) last_hollow_y = y + 1;
              }
          }

        if((first_hollow_y < last_hollow_y) &&
           ((first_hollow_y > tr.y0) || (last_hollow_y < tr.y1)))
          {
            if(first_hollow_y > tr.y0)
              l::split_sparse_rect(bitmap_,{tr.x0,tr.y0,tr.x1,first_hollow_y},depth_ + 1,out_);
            l::split_sparse_rect(bitmap_,{tr.x0,first_hollow_y,tr.x1,last_hollow_y},depth_ + 1,out_);
            if(last_hollow_y < tr.y1)
              l::split_sparse_rect(bitmap_,{tr.x0,last_hollow_y,tr.x1,tr.y1},depth_ + 1,out_);
            return;
          }
      }

    out_.push_back(tr);
  }

  static
  void
  build_sparse_entries(const Options::ToCEL              &opts_,
                       const Bitmap                      &bitmap_,
                       std::vector<WriteFile::CelEntry>  &entries_)
  {
    std::vector<RectBox> boxes;
    l::split_sparse_rect(bitmap_,{0,0,bitmap_.w,bitmap_.h},0,boxes);
    if(boxes.size() < 2)
      return;

    Options::ToCEL sub_opts = opts_;
    sub_opts.trim = false;

    entries_.clear();
    entries_.reserve(boxes.size());
    for(const auto &b : boxes)
      {
        Bitmap sub = l::crop_bitmap(bitmap_,b.x0,b.y0,(b.x1 - b.x0),(b.y1 - b.y0));
        WriteFile::CelEntry entry;
        if(!l::build_single_entry(sub_opts,sub,static_cast<int>(b.x0),static_cast<int>(b.y0),entry))
          {
            entries_.clear();
            return;
          }
        entries_.push_back(std::move(entry));
      }

    l::finalize_multi_entries(entries_,opts_.write_plut,opts_.pack_pluts);
  }

  static
  bool
  rows_equal(const Bitmap &b_,
             const size_t  y0_,
             const size_t  y1_)
  {
    for(size_t x = 0; x < b_.w; ++x)
      if(!l::same_rgb0555_or_alpha(b_.xy(x,y0_),b_.xy(x,y1_)))
        return false;
    return true;
  }

  static
  bool
  cols_equal(const Bitmap &b_,
             const size_t  x0_,
             const size_t  x1_)
  {
    for(size_t y = 0; y < b_.h; ++y)
      if(!l::same_rgb0555_or_alpha(b_.xy(x0_,y),b_.xy(x1_,y)))
        return false;
    return true;
  }

  static
  void
  build_run_collapsed_entries(const Options::ToCEL              &opts_,
                              const Bitmap                      &bitmap_,
                              std::vector<WriteFile::CelEntry>  &best_entries_)
  {
    struct Span { size_t start; size_t len; bool repeated; };
    static constexpr size_t MIN_RUN = 4;

    auto build_spans = [&](const size_t total_, auto eq_fn_) -> std::vector<Span>
    {
      std::vector<Span> raw;
      size_t i = 0;
      while(i < total_)
        {
          size_t j = i + 1;
          while((j < total_) && eq_fn_(i,j))
            ++j;
          raw.push_back({i,j - i,(j - i) >= MIN_RUN});
          i = j;
        }
      std::vector<Span> merged;
      for(const auto &s : raw)
        {
          if(!s.repeated && !merged.empty() && !merged.back().repeated)
            merged.back().len += s.len;
          else
            merged.push_back(s);
        }
      return merged;
    };

    const std::vector<Span> y_spans = build_spans(bitmap_.h,[&](size_t a, size_t b){ return l::rows_equal(bitmap_,a,b); });
    const std::vector<Span> x_spans = build_spans(bitmap_.w,[&](size_t a, size_t b){ return l::cols_equal(bitmap_,a,b); });

    const bool has_y_rep = std::any_of(y_spans.begin(),y_spans.end(),[](const Span &s){ return s.repeated; });
    const bool has_x_rep = std::any_of(x_spans.begin(),x_spans.end(),[](const Span &s){ return s.repeated; });
    if(!has_y_rep && !has_x_rep)
      return;

    Options::ToCEL sub_opts = opts_;
    sub_opts.trim = false;
    size_t best_size = std::numeric_limits<size_t>::max();

    auto try_grid = [&](const std::vector<Span> &ys_, const std::vector<Span> &xs_)
    {
      const size_t ncells = (ys_.size() * xs_.size());
      if((ncells == 0) || (ncells > 12))
        return;

      std::vector<WriteFile::CelEntry> cand;
      for(const auto &ys : ys_)
        {
          for(const auto &xs : xs_)
            {
              const size_t cw = (xs.repeated ? 1 : xs.len);
              const size_t ch = (ys.repeated ? 1 : ys.len);
              const int kx = (xs.repeated ? static_cast<int>(xs.len) : 1);
              const int ky = (ys.repeated ? static_cast<int>(ys.len) : 1);

              Bitmap sub = l::crop_bitmap(bitmap_,xs.start,ys.start,cw,ch);
              bool all_trans = true;
              for(size_t py = 0; (py < ch) && all_trans; ++py)
                for(size_t px = 0; px < cw; ++px)
                  if(sub.xy(px,py)->a != 0) { all_trans = false; break; }
              if(all_trans)
                continue;

              WriteFile::CelEntry entry;
              if(!l::build_single_entry(sub_opts,sub,static_cast<int>(xs.start),static_cast<int>(ys.start),entry,kx,ky))
                return;
              cand.push_back(std::move(entry));
            }
        }

      if(cand.empty())
        return;

      l::finalize_multi_entries(cand,opts_.write_plut,opts_.pack_pluts);
      const size_t sz = l::entries_file_size(cand,opts_.write_plut);
      if(sz < best_size)
        {
          best_size = sz;
          best_entries_ = std::move(cand);
        }
    };

    const std::vector<Span> whole_y = {{0,bitmap_.h,false}};
    const std::vector<Span> whole_x = {{0,bitmap_.w,false}};
    if(has_y_rep)
      try_grid(y_spans,whole_x);
    if(has_x_rep)
      try_grid(whole_y,x_spans);
    if(has_y_rep && has_x_rep)
      try_grid(y_spans,x_spans);
  }

  static
  void
  build_band_entries(const Options::ToCEL              &opts_,
                     const Bitmap                      &bitmap_,
                     std::vector<WriteFile::CelEntry>  &best_entries_)
  {
    if(bitmap_.h < 8)
      return;

    auto color_tier = [](const size_t c_) -> int
    {
      if(c_ <= 2)  return 1;
      if(c_ <= 4)  return 2;
      if(c_ <= 16) return 4;
      if(c_ <= 32) return 6;
      return 16;
    };

    // Candidate 1: Natural palette-tier boundary cuts (min 4 rows per band, max 8 bands).
    std::vector<std::pair<size_t,size_t>> natural_bands;
    {
      std::bitset<32768> seen;
      size_t count = 0;
      size_t band_y0 = 0;

      for(size_t y = 0; y < bitmap_.h; ++y)
        {
          std::bitset<32768> row_seen;
          size_t added = 0;
          for(size_t x = 0; x < bitmap_.w; ++x)
            {
              const RGBA8888 *p = bitmap_.xy(x,y);
              if(p->a == 0)
                continue;
              const u16 c = (RGBA8888Converter::to_rgb0555(p) & 0x7FFF);
              if(!seen.test(c) && !row_seen.test(c))
                ++added;
              row_seen.set(c);
            }

          if(((y - band_y0) >= 4) &&
             (natural_bands.size() < 7) &&
             (color_tier(count + added) > color_tier(count)))
            {
              natural_bands.push_back({band_y0,y});
              band_y0 = y;
              seen = row_seen;
              count = row_seen.count();
            }
          else
            {
              seen |= row_seen;
              count += added;
            }
        }
      natural_bands.push_back({band_y0,bitmap_.h});
    }

    size_t best_size = std::numeric_limits<size_t>::max();
    Options::ToCEL sub_opts = opts_;
    sub_opts.trim = false;
    if(sub_opts.find_smallest.empty())
      sub_opts.find_smallest = "regular";

    auto try_bands = [&](const std::vector<std::pair<size_t,size_t>> &bands_)
    {
      if(bands_.size() < 2)
        return;

      std::vector<WriteFile::CelEntry> cand;
      cand.reserve(bands_.size());
      for(const auto &br : bands_)
        {
          Bitmap sub = l::crop_bitmap(bitmap_,0,br.first,bitmap_.w,br.second - br.first);
          WriteFile::CelEntry entry;
          if(!l::build_single_entry(sub_opts,sub,0,static_cast<int>(br.first),entry))
            return;
          cand.push_back(std::move(entry));
        }

      l::finalize_multi_entries(cand,opts_.write_plut,opts_.pack_pluts);
      const size_t sz = l::entries_file_size(cand,opts_.write_plut);
      if(sz < best_size)
        {
          best_size = sz;
          best_entries_ = std::move(cand);
        }
    };

    try_bands(natural_bands);

    // Candidate 2: Uniform horizontal K-band partitions (K=2,4,8) for high-color images.
    for(const size_t k : {size_t(2), size_t(4), size_t(8)})
      {
        if((bitmap_.h / k) < 4)
          continue;
        std::vector<std::pair<size_t,size_t>> ubands;
        for(size_t i = 0; i < k; ++i)
          {
            const size_t y0 = ((i * bitmap_.h) / k);
            const size_t y1 = (((i + 1) * bitmap_.h) / k);
            if(y1 > y0)
              ubands.push_back({y0,y1});
          }
        try_bands(ubands);
      }
  }

  static
  void
  convert(const fs::path       &filepath_,
          const Options::ToCEL &opts_,
          Bitmap               &bitmap_)
  {
    WriteFile::CelEntry single;
    if(!l::build_single_entry(opts_,bitmap_,0,0,single))
      return;

    if(!opts_.write_plut)
      single.plut.clear();

    const bool prefer_speed = (opts_.optimize == "speed");
    std::vector<WriteFile::CelEntry> best_entries = {single};
    uint64_t best_metric =
      (prefer_speed ?
       l::entries_speed_cost(best_entries,opts_.write_plut) :
       static_cast<uint64_t>(l::entries_file_size(best_entries,opts_.write_plut)));

    auto consider_entries = [&](std::vector<WriteFile::CelEntry> &&cand_)
    {
      if(cand_.empty())
        return;
      const uint64_t m =
        (prefer_speed ?
         l::entries_speed_cost(cand_,opts_.write_plut) :
         static_cast<uint64_t>(l::entries_file_size(cand_,opts_.write_plut)));
      if(m < best_metric)
        {
          best_metric = m;
          best_entries = std::move(cand_);
        }
    };

    if(opts_.split_sparse)
      {
        std::vector<WriteFile::CelEntry> sparse_entries;
        l::build_sparse_entries(opts_,bitmap_,sparse_entries);
        consider_entries(std::move(sparse_entries));
      }

    if(opts_.collapse_runs)
      {
        std::vector<WriteFile::CelEntry> run_entries;
        l::build_run_collapsed_entries(opts_,bitmap_,run_entries);
        consider_entries(std::move(run_entries));
      }

    if(opts_.split_bands)
      {
        std::vector<WriteFile::CelEntry> band_entries;
        l::build_band_entries(opts_,bitmap_,band_entries);
        consider_entries(std::move(band_entries));
      }

    bitmap_.set("rotation",fmt::to_string(best_entries[0].rotation));
    fs::path filepath = l::generate_filepath(filepath_,
                                             opts_.output_path,
                                             bitmap_,
                                             best_entries[0].ccc);

    if(best_entries.size() >= 2)
      {
        WriteFile::cels(filepath,best_entries);
        fmt::print(" - {}\n",filepath);
        return;
      }

    l::write_file(filepath,opts_,best_entries[0].ccc,best_entries[0].pdat,best_entries[0].plut);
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
  bool
  handle_file(const fs::path       &filepath_,
              const Options::ToCEL &opts_)
  {
    fmt::print("{}:\n",filepath_);

    if(l::same_extension(filepath_,opts_))
      {
        fmt::print(" - INFO - skipping file with target extension\n");
        return true;
      }

    try
      {
        l::to_cel(filepath_,opts_);
        return true;
      }
    catch(const std::system_error &e_)
      {
        fmt::print(" - ERROR - {} - {} ({})\n",filepath_,e_.what(),e_.code().message());
      }
    catch(const std::exception &e_)
      {
        fmt::print(" - ERROR - {} - {}\n",filepath_,e_.what());
      }

    return false;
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

            for(const fs::directory_entry &sub_de : diriter)
              {
                if(sub_de.is_regular_file())
                  rv.emplace_back(sub_de.path());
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
    bool success = true;
    Options::PathVec filepaths;

    filepaths = l::get_filepaths(opts_.filepaths);

    for(const auto &filepath : filepaths)
      {
        if(!l::handle_file(filepath,opts_))
          success = false;
      }

    if(!success)
      throw fmt::exception("one or more CEL conversions failed");
  }
}
