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

#include "convert.hpp"

#include "bitmap.hpp"
#include "bits_and_bytes.hpp"
#include "bitstream.hpp"
#include "bpp.hpp"
#include "byte_reader.hpp"
#include "ccb_flags.hpp"
#include "cel_control_chunk.hpp"
#include "cel_packer.hpp"
#include "cel_types.hpp"
#include "chunk_ids.hpp"
#include "chunk_reader.hpp"
#include "identify_file.hpp"
#include "image_control_chunk.hpp"
#include "packed.hpp"
#include "pdat.hpp"
#include "pixel_converter.hpp"
#include "pixel_writer.hpp"
#include "pixel_writer_coded_8bpp_amv.hpp"
#include "read_file.hpp"
#include "vecrw.hpp"
#include "video_image.hpp"

#include "fmt.hpp"

#include <bitset>
#include <cstddef>
#include <optional>

namespace fs = std::filesystem;

#define CODED    (1 << 7)
#define UNCODED  (0 << 7)
#define PACKED   (1 << 6)
#define UNPACKED (0 << 6)
#define LRFORM   (1 << 5)
#define LINEAR   (0 << 5)


static
u32
round_up(const u32 number_,
         const u32 multiple_)
{
  return (((number_ + multiple_ - 1) / multiple_) * multiple_);
}

static
void
resize_pdat(const size_t  w_,
            const size_t  h_,
            const size_t  bpp_,
            ByteVec      &pdat_)
{
  const size_t row_bits = std::max<size_t>(round_up(w_ * bpp_,32),2 * BITS_PER_WORD);

  pdat_.resize((row_bits / BITS_PER_BYTE) * h_);
}

static
int
coded_colors(int bpp_)
{
  switch(bpp_)
    {
    case 1:
      return 2;
    case 2:
      return 4;
    case 4:
      return 16;
    case 6:
    case 8:
    case 16:
    default:
      return 32;
    }
}

static
u32
count_rgb0555_colors(const Bitmap &bitmap_)
{
  std::bitset<32768> seen;

  for(size_t y = 0; y < bitmap_.h; y++)
    {
      for(size_t x = 0; x < bitmap_.w; x++)
        {
          const RGBA8888 *c = bitmap_.xy(x,y);

          if(c->a == 0)
            continue;

          seen.set(RGBA8888Converter::to_rgb0555(c) & 0x7FFF);
        }
    }

  return static_cast<u32>(seen.count());
}

static
void
check_coded_colors(const Bitmap &bitmap_,
                   const int     bpp_)
{
  u32 colors;
  u32 max_colors;

  colors = ::count_rgb0555_colors(bitmap_);
  max_colors = ::coded_colors(bpp_);
  if(colors > max_colors)
    throw fmt::exception("input image has {} colors, more than the {} coded colors ({}bpp) possible",
                         colors,
                         max_colors,
                         bpp_);
}

void
convert::banner_to_bitmap(cspan<u8>       data_,
                          std::vector<Bitmap> &bitmaps_)
{
  VideoImage vi;
  ByteReader br;

  if(data_.size() < sizeof(VideoImage))
    throw fmt::exception("banner file is truncated: {} bytes",data_.size());

  br.reset(data_)
    .readbe(vi.vi_Version)
    .read(vi.vi_Pattern,sizeof(vi.vi_Pattern))
    .readbe(vi.vi_Size)
    .readbe(vi.vi_Height)
    .readbe(vi.vi_Width)
    .readbe(vi.vi_Depth)
    .readbe(vi.vi_Type)
    .readbe(vi.vi_Reserved1)
    .readbe(vi.vi_Reserved2)
    .readbe(vi.vi_Reserved3);

  if((vi.vi_Width == 0) || (vi.vi_Height == 0) || (vi.vi_Height & 1))
    throw fmt::exception("invalid banner dimensions: {}x{}",vi.vi_Width,vi.vi_Height);

  switch(vi.vi_Depth)
    {
    case 16:
      {
        cPDAT pdat(data_,sizeof(vi));
        bitmaps_.emplace_back(vi.vi_Width,vi.vi_Height);
        convert::uncoded_unpacked_lrform_16bpp_to_bitmap(pdat,bitmaps_.back());
      }
      break;
    default:
      throw fmt::exception("unsupported bit depth: {}",vi.vi_Depth);
    }
}

static
u32
pixc_half_pdv(const u16 half_)
{
  switch(half_ & PPMPC_DF_MASK)
    {
    case PPMPC_DF_2:  return 2;
    case PPMPC_DF_4:  return 4;
    case PPMPC_DF_8:  return 8;
    case PPMPC_DF_16: return 16;
    }
  return 8;
}

static
void
to_bitmap(CelControlChunk &ccc_,
          cPDAT            pdat_,
          const PLUT      &plut_,
          Bitmap          &b_)
{
  if((ccc_.ccb_Width <= 0) || (ccc_.ccb_Height <= 0))
    throw fmt::exception("invalid CEL dimensions: {}x{}",ccc_.ccb_Width,ccc_.ccb_Height);

  const u16 ppmpc_p0 = static_cast<u16>(ccc_.ccb_PPMPC & 0xFFFF);
  const u16 ppmpc_p1 = static_cast<u16>((ccc_.ccb_PPMPC >> 16) & 0xFFFF);
  const u32 amv_pdv0 = (((ppmpc_p0 & PPMPC_MS_MASK) == PPMPC_MS_PIN) ? ::pixc_half_pdv(ppmpc_p0) : 0u);
  const u32 amv_pdv1 = (((ppmpc_p1 & PPMPC_MS_MASK) == PPMPC_MS_PIN) ? ::pixc_half_pdv(ppmpc_p1) : 0u);

  b_.reset(ccc_.ccb_Width,ccc_.ccb_Height);
  switch(ccc_.type())
    {
    case UNCODED_UNPACKED_LINEAR_8BPP:
      if(ccc_.rep8())
        convert::uncoded_unpacked_linear_rep8_8bpp_to_bitmap(pdat_,b_);
      else
        convert::uncoded_unpacked_linear_8bpp_to_bitmap(pdat_,b_);
      break;
    case UNCODED_UNPACKED_LINEAR_16BPP:
      convert::uncoded_unpacked_linear_16bpp_to_bitmap(pdat_,b_);
      break;
    case UNCODED_UNPACKED_LRFORM_16BPP:
      if(ccc_.ccb_Height & 1)
        b_.reset(ccc_.ccb_Width,ccc_.ccb_Height+1);
      convert::uncoded_unpacked_lrform_16bpp_to_bitmap(pdat_,b_);
      break;
    case UNCODED_PACKED_LINEAR_8BPP:
      convert::uncoded_packed_linear_8bpp_to_bitmap(pdat_,b_,ccc_.rep8());
      break;
    case UNCODED_PACKED_LINEAR_16BPP:
      convert::uncoded_packed_linear_16bpp_to_bitmap(pdat_,b_);
      break;
    case CODED_PACKED_LINEAR_1BPP:
      convert::coded_packed_linear_1bpp_to_bitmap(pdat_,plut_,ccc_.pluta(),b_);
      break;
    case CODED_PACKED_LINEAR_2BPP:
      convert::coded_packed_linear_2bpp_to_bitmap(pdat_,plut_,ccc_.pluta(),b_);
      break;
    case CODED_PACKED_LINEAR_4BPP:
    case CODED_PACKED_LRFORM_4BPP: // LRFORM flag meaningless
      convert::coded_packed_linear_4bpp_to_bitmap(pdat_,plut_,ccc_.pluta(),b_);
      break;
    case CODED_PACKED_LINEAR_6BPP:
      convert::coded_packed_linear_6bpp_to_bitmap(pdat_,plut_,ccc_.pluta(),b_,ccc_.ccb_PPMPC,ccc_.ccb_Flags);
      break;
    case CODED_PACKED_LINEAR_8BPP:
      convert::coded_packed_linear_8bpp_to_bitmap(pdat_,plut_,amv_pdv0,b_,amv_pdv1,ccc_.ccb_Flags);
      break;
    case CODED_PACKED_LINEAR_16BPP:
      convert::coded_packed_linear_16bpp_to_bitmap(pdat_,plut_,ccc_.pluta(),b_,ccc_.ccb_PPMPC,ccc_.ccb_Flags);
      break;

    case CODED_UNPACKED_LINEAR_1BPP:
      convert::coded_unpacked_linear_1bpp_to_bitmap(pdat_,plut_,ccc_.pluta(),b_);
      break;
    case CODED_UNPACKED_LINEAR_2BPP:
      convert::coded_unpacked_linear_2bpp_to_bitmap(pdat_,plut_,ccc_.pluta(),b_);
      break;
    case CODED_UNPACKED_LINEAR_4BPP:
      convert::coded_unpacked_linear_4bpp_to_bitmap(pdat_,plut_,ccc_.pluta(),b_);
      break;
    case CODED_UNPACKED_LINEAR_6BPP:
      convert::coded_unpacked_linear_6bpp_to_bitmap(pdat_,plut_,ccc_.pluta(),b_,ccc_.ccb_PPMPC,ccc_.ccb_Flags);
      break;
    case CODED_UNPACKED_LINEAR_8BPP:
      convert::coded_unpacked_linear_8bpp_to_bitmap(pdat_,plut_,amv_pdv0,b_,amv_pdv1,ccc_.ccb_Flags);
      break;
    case CODED_UNPACKED_LINEAR_16BPP:
      convert::coded_unpacked_linear_16bpp_to_bitmap(pdat_,plut_,ccc_.pluta(),b_,ccc_.ccb_PPMPC,ccc_.ccb_Flags);
      break;

    default:
      throw fmt::exception("not yet supported CEL format: "
                           "coded={}; packed={}; lrform={}; bpp={};",
                           ccc_.coded(),
                           ccc_.packed(),
                           ccc_.lrform(),
                           ccc_.bpp());
    }

  if(!ccc_.bgnd())
    b_.make_transparent(Bitmap::Color::BLACK);
}

static
std::optional<PLUT>
get_cel_file_plut(cspan<u8> data_)
{
  PLUT plut;
  ChunkVec chunks;

  ChunkReader::chunkify(data_,chunks);
  for(auto const &chunk : chunks)
    {
      if(chunk.id() != CHUNK_PLUT)
        continue;

      plut = chunk;

      return plut;
    }

  return {};
}

static
void
overlay_hw_plut(const Chunk           &chunk_,
                const CelControlChunk &ccc_,
                PLUT                  &hw_plut_)
{
  if(hw_plut_.size() < 32)
    hw_plut_.resize(32,0);

  if(ccc_ && !(ccc_.ccb_Flags & CCB_LDPLUT))
    return;

  PLUT loaded;
  loaded = chunk_;

  const size_t dma_cap =
    ((ccc_ && (ccc_.bpp() > 0)) ? hw_plut_.min_size(ccc_.bpp()) : 32);
  const size_t count = std::min<size_t>({size_t(32),loaded.size(),dma_cap});
  for(size_t i = 0; i < count; ++i)
    hw_plut_[i] = loaded[i];
}

struct CCBIntAffine
{
  s64 x   = 0;
  s64 y   = 0;
  s64 hdx = 1;
  s64 hdy = 0;
  s64 vdx = 0;
  s64 vdy = 1;
  s64 min_x = 0;
  s64 min_y = 0;
  s64 max_x = 0;
  s64 max_y = 0;

  bool
  is_identity() const
  {
    return ((x == 0) && (y == 0) &&
            (hdx == 1) && (hdy == 0) &&
            (vdx == 0) && (vdy == 1));
  }
};

static
bool
extract_ccb_int_affine(const CelControlChunk &ccc_,
                       const Bitmap          &raw_,
                       CCBIntAffine          &out_)
{
  static constexpr s64 FP16 = (1LL << 16);
  static constexpr s64 FP20 = (1LL << 20);
  static constexpr s64 MAX_CANVAS_DIM = 4096;

  if(((ccc_.ccb_Flags & CCB_LDPRS) && ((ccc_.ccb_ddx != 0) || (ccc_.ccb_ddy != 0))) ||
     (raw_.w == 0) || (raw_.h == 0))
    return false;

  const s64 rx   = ((ccc_.ccb_Flags & CCB_YOXY)   ? static_cast<s64>(ccc_.ccb_X)   : 0);
  const s64 ry   = ((ccc_.ccb_Flags & CCB_YOXY)   ? static_cast<s64>(ccc_.ccb_Y)   : 0);
  const s64 rhdx = ((ccc_.ccb_Flags & CCB_LDSIZE) ? static_cast<s64>(ccc_.ccb_hdx) : FP20);
  const s64 rhdy = ((ccc_.ccb_Flags & CCB_LDSIZE) ? static_cast<s64>(ccc_.ccb_hdy) : 0);
  const s64 rvdx = ((ccc_.ccb_Flags & CCB_LDSIZE) ? static_cast<s64>(ccc_.ccb_vdx) : 0);
  const s64 rvdy = ((ccc_.ccb_Flags & CCB_LDSIZE) ? static_cast<s64>(ccc_.ccb_vdy) : FP16);

  if(((rx % FP16) != 0) || ((ry % FP16) != 0) ||
     ((rhdx % FP20) != 0) || ((rhdy % FP20) != 0) ||
     ((rvdx % FP16) != 0) || ((rvdy % FP16) != 0))
    return false;

  out_.x   = (rx / FP16);
  out_.y   = (ry / FP16);
  out_.hdx = (rhdx / FP20);
  out_.hdy = (rhdy / FP20);
  out_.vdx = (rvdx / FP16);
  out_.vdy = (rvdy / FP16);

  const bool axis_aligned =
    (((out_.hdy == 0) && (out_.vdx == 0) && (out_.hdx != 0) && (out_.vdy != 0)) ||
     ((out_.hdx == 0) && (out_.vdy == 0) && (out_.hdy != 0) && (out_.vdx != 0)));
  if(!axis_aligned)
    return false;

  const s64 w = static_cast<s64>(raw_.w);
  const s64 h = static_cast<s64>(raw_.h);
  const s64 x0 = out_.x;
  const s64 x1 = out_.x + (w * out_.hdx);
  const s64 x2 = out_.x + (h * out_.vdx);
  const s64 x3 = out_.x + (w * out_.hdx) + (h * out_.vdx);
  const s64 y0 = out_.y;
  const s64 y1 = out_.y + (w * out_.hdy);
  const s64 y2 = out_.y + (h * out_.vdy);
  const s64 y3 = out_.y + (w * out_.hdy) + (h * out_.vdy);

  out_.min_x = std::min({x0,x1,x2,x3});
  out_.max_x = std::max({x0,x1,x2,x3});
  out_.min_y = std::min({y0,y1,y2,y3});
  out_.max_y = std::max({y0,y1,y2,y3});

  if((out_.min_x < 0) || (out_.min_y < 0) ||
     (out_.max_x <= 0) || (out_.max_y <= 0) ||
     (out_.max_x > MAX_CANVAS_DIM) || (out_.max_y > MAX_CANVAS_DIM))
    return false;

  return true;
}

static
void
blit_ccb_int_affine(const Bitmap       &raw_,
                    const CCBIntAffine &xf_,
                    Bitmap             &canvas_)
{
  for(size_t v = 0; v < raw_.h; ++v)
    {
      for(size_t u = 0; u < raw_.w; ++u)
        {
          const RGBA8888 src = *raw_.xy(u,v);
          if(src.a == 0)
            continue;

          const s64 xa = xf_.x + (static_cast<s64>(u) * xf_.hdx) + (static_cast<s64>(v) * xf_.vdx);
          const s64 xb = xa + xf_.hdx + xf_.vdx;
          const s64 ya = xf_.y + (static_cast<s64>(u) * xf_.hdy) + (static_cast<s64>(v) * xf_.vdy);
          const s64 yb = ya + xf_.hdy + xf_.vdy;

          const size_t px0 = static_cast<size_t>(std::min(xa,xb));
          const size_t px1 = static_cast<size_t>(std::max(xa,xb));
          const size_t py0 = static_cast<size_t>(std::min(ya,yb));
          const size_t py1 = static_cast<size_t>(std::max(ya,yb));

          for(size_t py = py0; py < py1; ++py)
            for(size_t px = px0; px < px1; ++px)
              *canvas_.xy(px,py) = src;
        }
    }
}

static
void
flush_ccb_chain(std::vector<std::pair<CelControlChunk,Bitmap>> &chain_,
                std::vector<Bitmap>                            &bitmaps_)
{
  if(chain_.empty())
    return;

  if(chain_.size() == 1)
    {
      CCBIntAffine xf;
      if(!::extract_ccb_int_affine(chain_[0].first,chain_[0].second,xf) || xf.is_identity())
        {
          bitmaps_.emplace_back(std::move(chain_[0].second));
        }
      else
        {
          Bitmap canvas(static_cast<uint64_t>(xf.max_x),static_cast<uint64_t>(xf.max_y));
          ::blit_ccb_int_affine(chain_[0].second,xf,canvas);
          bitmaps_.emplace_back(std::move(canvas));
        }
      chain_.clear();
      return;
    }

  std::vector<CCBIntAffine> xfs(chain_.size());
  s64 max_x = 0;
  s64 max_y = 0;
  bool can_composite = true;

  for(size_t i = 0; i < chain_.size(); ++i)
    {
      if(!::extract_ccb_int_affine(chain_[i].first,chain_[i].second,xfs[i]))
        {
          can_composite = false;
          break;
        }
      if(xfs[i].max_x > max_x) max_x = xfs[i].max_x;
      if(xfs[i].max_y > max_y) max_y = xfs[i].max_y;
    }

  if(!can_composite || (max_x <= 0) || (max_y <= 0))
    {
      for(auto &item : chain_)
        bitmaps_.emplace_back(std::move(item.second));
      chain_.clear();
      return;
    }

  Bitmap canvas(static_cast<uint64_t>(max_x),static_cast<uint64_t>(max_y));
  for(size_t i = 0; i < chain_.size(); ++i)
    ::blit_ccb_int_affine(chain_[i].second,xfs[i],canvas);

  bitmaps_.emplace_back(std::move(canvas));
  chain_.clear();
}

static
void
emit_ccb_piece(CelControlChunk                                &ccc_,
               cPDAT                                           pdat_,
               const PLUT                                     &plut_,
               std::vector<std::pair<CelControlChunk,Bitmap>> &chain_,
               std::vector<Bitmap>                            &bitmaps_)
{
  if(!(ccc_.ccb_Flags & CCB_SKIP))
    {
      Bitmap raw;
      ::to_bitmap(ccc_,pdat_,plut_,raw);
      chain_.emplace_back(ccc_,std::move(raw));
    }

  if(ccc_.ccb_Flags & CCB_LAST)
    ::flush_ccb_chain(chain_,bitmaps_);
}

static
cPDAT
extract_pdat_and_preamble(const Chunk     &chunk_,
                          CelControlChunk &ccc_)
{
  if(!ccc_)
    throw fmt::exception("PDAT chunk precedes CCB chunk");

  const u32 offset = (ccc_.ccbpre() ? 0u : (ccc_.packed() ? 4u : 8u));
  if(chunk_.data_size() < offset)
    throw fmt::exception("PDAT chunk too small for preamble: {} < {}",
                         chunk_.data_size(),offset);

  if(!ccc_.ccbpre())
    {
      ByteReader br;
      br.reset(chunk_.data(),offset);
      ccc_.ccb_PRE0 = br.u32be();
      if(ccc_.unpacked())
        ccc_.ccb_PRE1 = br.u32be();
    }

  return cPDAT(chunk_.data(),chunk_.data_size() - offset,offset);
}

void
convert::cel_to_bitmap(cspan<u8>       data_,
                       std::vector<Bitmap> &bitmaps_)
{
  ChunkVec chunks;
  CelControlChunk ccc;
  cPDAT pdat;
  PLUT plut;
  std::vector<std::pair<CelControlChunk,Bitmap>> chain;

  plut.assign(32,0);
  ChunkReader::chunkify(data_,chunks);

  for(const auto &chunk : chunks)
    {
      switch(chunk.id())
        {
        case CHUNK_CCB:
          {
            if(ccc && pdat)
              ::emit_ccb_piece(ccc,pdat,plut,chain,bitmaps_);

            ccc  = chunk;
            pdat = cPDAT();
          }
          break;
        case CHUNK_PDAT:
          {
            if(ccc && pdat)
              ::emit_ccb_piece(ccc,pdat,plut,chain,bitmaps_);

            pdat = ::extract_pdat_and_preamble(chunk,ccc);
          }
          break;
        case CHUNK_PLUT:
          ::overlay_hw_plut(chunk,ccc,plut);
          break;
        case CHUNK_ANIM:
          break;
        case CHUNK_XTRA:
          break;
        case CHUNK_CPYR:
          //fmt::print("Copyright: {}\n",(const char*)chunk.data());
          break;
        case CHUNK_DESC:
          //fmt::print("Description: {}\n",(const char*)chunk.data());
          break;
        case CHUNK_KWRD:
          //fmt::print("Keywords: {}\n",(const char*)chunk.data());
          break;
        case CHUNK_CRDT:
          //fmt::print("Credits: {}\n",(const char*)chunk.data());
          break;
        default:
          fmt::print("WARNING - unknown chunk ID: {}\n",chunk.idstr());
          break;
        }
    }

  if(ccc && pdat)
    ::emit_ccb_piece(ccc,pdat,plut,chain,bitmaps_);

  ::flush_ccb_chain(chain,bitmaps_);
}

void
convert::anim_to_bitmap(cspan<u8>       data_,
                        std::vector<Bitmap> &bitmaps_)
{
  ChunkVec chunks;
  CelControlChunk ccc;
  PLUT plut;

  plut.assign(32,0);
  ChunkReader::chunkify(data_,chunks);

  for(auto &chunk : chunks)
    {
      switch(chunk.id())
        {
        case CHUNK_CCB:
          ccc = chunk;
          break;
        case CHUNK_PDAT:
          {
            cPDAT pdat = ::extract_pdat_and_preamble(chunk,ccc);
            bitmaps_.emplace_back();
            ::to_bitmap(ccc,pdat,plut,bitmaps_.back());
          }
          break;
        case CHUNK_PLUT:
          ::overlay_hw_plut(chunk,ccc,plut);
          break;
        case CHUNK_ANIM:
          break;
        case CHUNK_XTRA:
          break;
        case CHUNK_CPYR:
          //fmt::print("Copyright: {}\n",(const char*)chunk.data());
          break;
        case CHUNK_DESC:
          //fmt::print("Description: {}\n",(const char*)chunk.data());
          break;
        case CHUNK_KWRD:
          //fmt::print("Keywords: {}\n",(const char*)chunk.data());
          break;
        case CHUNK_CRDT:
          //fmt::print("Credits: {}\n",(const char*)chunk.data());
          break;
        default:
          //fmt::print("WARNING - unknown chunk ID: {}\n",chunk.idstr());
          break;
        }
    }
}

void
convert::lrform_to_bitmap(cspan<u8>  data_,
                          BitmapVec &bitmaps_)
{
  cPDAT pdat(data_.data(),data_.size());

  if(data_.size() == (320 * 240 * 2))
    bitmaps_.emplace_back(320,240);
  else if(data_.size() == (352 * 288 * 2))
    bitmaps_.emplace_back(352,288);
  else
    throw fmt::exception("data must be exactly 153600 or 202752 bytes");

  convert::uncoded_unpacked_lrform_16bpp_to_bitmap(pdat,bitmaps_.back());
}

void
convert::to_bitmap(cspan<u8>  data_,
                   BitmapVec &bitmaps_)
{
  u32 type;

  type = IdentifyFile::identify(data_);
  switch(type)
    {
    case FILE_ID_3DO_CEL:
      convert::cel_to_bitmap(data_,bitmaps_);
      break;
    case FILE_ID_3DO_BANNER:
      convert::banner_to_bitmap(data_,bitmaps_);
      break;
    case FILE_ID_3DO_IMAGE:
      convert::imag_to_bitmap(data_,bitmaps_);
      break;
    case FILE_ID_3DO_ANIM:
      convert::anim_to_bitmap(data_,bitmaps_);
      break;
    case FILE_ID_3DO_LRFORM:
      convert::lrform_to_bitmap(data_,bitmaps_);
      break;
    case FILE_ID_BMP:
    case FILE_ID_PNG:
    case FILE_ID_JPG:
    case FILE_ID_GIF:
    case FILE_ID_PSD:
    case FILE_ID_PIC:
    case FILE_ID_PNM:
    case FILE_ID_HDR:
    case FILE_ID_TGA:
      {
        Bitmap b;
        stbi_load(data_,b);
        bitmaps_.emplace_back(std::move(b));
      }
      break;
    case FILE_ID_NFS_SHPM:
      convert::nfs_shpm_to_bitmap(data_,bitmaps_);
      break;
    case FILE_ID_NFS_WWWW:
      convert::nfs_wwww_to_bitmap(data_,bitmaps_);
      break;
    default:
      throw std::runtime_error("unknown image type");
    }

  if(bitmaps_.size() > 1)
    {
      unsigned i = 0;
      unsigned const width = (std::floor(std::log10(bitmaps_.size())) + 1);
      for(auto &bitmap : bitmaps_)
        bitmap.set("index",fmt::format("{:0{}}",i++,width));
    }
}

void
convert::to_bitmap(const fs::path &filepath_,
                   BitmapVec      &bitmaps_)
{
  ByteVec data;

  ReadFile::read(filepath_,data);
  if(data.empty())
    throw fmt::exception("file empty: {}",filepath_);

  const size_t start_idx = bitmaps_.size();

  convert::to_bitmap(data,bitmaps_);

  for(size_t i = start_idx; i < bitmaps_.size(); i++)
    {
      bitmaps_[i].set("filename",filepath_.filename().stem().string());
    }
}

static
bool
can_use_unpacked_zero_transparency(const Bitmap            &bitmap_,
                                   const RGBA8888Converter &pc_,
                                   const size_t             height_)
{
  bool has_transparency = false;

  for(size_t y = 0; y < height_; ++y)
    {
      for(size_t x = 0; x < bitmap_.w; ++x)
        {
          const RGBA8888 *pixel = bitmap_.xy(x,y);

          if(pixel->a == 0)
            has_transparency = true;
          else if(pc_.convert(pixel) == 0)
            return false;
        }
    }

  return has_transparency;
}

static
bool
can_use_unpacked_zero_transparency(const Bitmap            &bitmap_,
                                   const RGBA8888Converter &pc_)
{
  return ::can_use_unpacked_zero_transparency(bitmap_,pc_,bitmap_.h);
}

static
void
load_or_build_plut(const Bitmap &bitmap_,
                   const int     bpp_,
                   PLUT         &plut_)
{
  if(bitmap_.has("external-palette"))
    {
      u32 filetype;
      ByteVec data;
      fs::path filepath;
      std::optional<PLUT> plut;

      filepath = bitmap_.get("external-palette");

      ReadFile::read(filepath,data);
      filetype = IdentifyFile::identify(data);
      if(!IdentifyFile::chunked_type(filetype))
        throw fmt::exception("'{}' does not appear to be a 3DO formated file",filepath);

      plut = ::get_cel_file_plut(data);
      if(plut)
        plut_ = plut.value();
      else
        throw fmt::exception("No CEL PLUT found in '{}'",filepath);
    }
  else
    {
      ::check_coded_colors(bitmap_,bpp_);
      plut_.build(bitmap_);
    }
}

static
u16
amv8_scale_rgb0555(const u16 base_,
                   const u32 m_,
                   const u32 shift_ = 3u)
{
  u32 r = (((base_ >> 10) & 0x1F) * m_) >> shift_;
  u32 g = (((base_ >>  5) & 0x1F) * m_) >> shift_;
  u32 b = (((base_ >>  0) & 0x1F) * m_) >> shift_;

  if(r > 31) r = 31;
  if(g > 31) g = 31;
  if(b > 31) b = 31;

  return static_cast<u16>((r << 10) | (g << 5) | b);
}

static
u16
eval_p1_6bpp_rgb0555(const u16 base_,
                     const u16 half_)
{
  const u32 mf = (((half_ & PPMPC_MF_MASK) >> PPMPC_MF_SHIFT) + 1u);
  const u32 df_bits = ((half_ & PPMPC_DF_MASK) >> PPMPC_DF_SHIFT);
  const u32 df_shift = ((df_bits == 0) ? 4u : df_bits);
  const bool add_pdc = (((half_ & PPMPC_2S_MASK) >> PPMPC_2S_SHIFT) == 3u);

  auto eval_ch = [&](u32 c_) -> u32
  {
    u32 v = ((c_ * mf) >> df_shift);
    if(add_pdc)
      v += c_;
    return ((v > 31u) ? 31u : v);
  };

  const u32 r = eval_ch((base_ >> 10) & 0x1F);
  const u32 g = eval_ch((base_ >>  5) & 0x1F);
  const u32 b = eval_ch((base_ >>  0) & 0x1F);
  return static_cast<u16>((r << 10) | (g << 5) | b);
}

static
bool
build_dual_pmode_6bpp(const Bitmap                &bitmap_,
                      const bool                   reserve_zero_,
                      PLUT                        &plut_,
                      std::unordered_map<u16, u8> &color_to_idx_,
                      u32                         &ppmpc_)
{
  std::bitset<32768> seen;
  std::vector<u16> uniq;

  for(size_t y = 0; y < bitmap_.h; ++y)
    {
      for(size_t x = 0; x < bitmap_.w; ++x)
        {
          const RGBA8888 *p = bitmap_.xy(x,y);
          if(p->a == 0)
            continue;

          const u16 c = (RGBA8888Converter::to_rgb0555(p) & 0x7FFF);
          if(reserve_zero_ && (c == 0))
            return false;
          if(!seen.test(c))
            {
              seen.set(c);
              uniq.push_back(c);
              if(uniq.size() > 64)
                return false;
            }
        }
    }

  if((uniq.size() <= 32) || (uniq.size() > 64))
    return false;

  const size_t max_bases = (reserve_zero_ ? 31 : 32);
  std::unordered_map<u16, size_t> col_to_pos;
  col_to_pos.reserve(uniq.size() * 2);
  for(size_t i = 0; i < uniq.size(); ++i)
    col_to_pos[uniq[i]] = i;

  // Hardware-verified P1 (upper 16 bits of ccb_PPMPC) modes paired with P0=0x1F00 (1x):
  // m/8 (m=7..1), m/16 (m=7,5,3,1), and (1 + m/8) boost via 2S=PDC (m=1..8).
  static constexpr u16 P1_CANDS[] = {
    0x1B00, 0x1700, 0x1300, 0x0F00, 0x0B00, 0x0700, 0x0300,
    0x1800, 0x1000, 0x0800, 0x0000,
    0x03C0, 0x07C0, 0x0BC0, 0x0FC0, 0x13C0, 0x17C0, 0x1BC0, 0x1FC0
  };

  for(const u16 p1_half : P1_CANDS)
    {
      const size_t n = uniq.size();
      std::vector<int> out_edge(n,-1);
      std::vector<int> in_deg(n,0);

      for(size_t i = 0; i < n; ++i)
        {
          const u16 dst = ::eval_p1_6bpp_rgb0555(uniq[i],p1_half);
          if(dst == uniq[i])
            continue;
          auto it = col_to_pos.find(dst);
          if(it != col_to_pos.end())
            {
              out_edge[i] = static_cast<int>(it->second);
              ++in_deg[it->second];
            }
        }

      // Exact maximum matching on a functional DAG (out-degree <= 1):
      // peel in-degree-0 nodes greedily.
      std::vector<bool> used(n,false);
      std::vector<size_t> queue;
      queue.reserve(n);
      for(size_t i = 0; i < n; ++i)
        if(in_deg[i] == 0)
          queue.push_back(i);

      std::vector<std::pair<size_t,int>> bases; // (base_idx, optional_p1_idx or -1)
      bases.reserve(max_bases);

      size_t qh = 0;
      while(qh < queue.size())
        {
          const size_t u = queue[qh++];
          if(used[u])
            continue;

          const int v = out_edge[u];
          if((v >= 0) && !used[v])
            {
              used[u] = true;
              used[v] = true;
              bases.push_back({u,v});
              const int w = out_edge[v];
              if((w >= 0) && !used[w])
                {
                  if(--in_deg[w] == 0)
                    queue.push_back(static_cast<size_t>(w));
                }
            }
        }

      for(size_t i = 0; i < n; ++i)
        {
          if(!used[i])
            bases.push_back({i,-1});
        }

      if(bases.size() > max_bases)
        continue;

      plut_.clear();
      color_to_idx_.clear();
      if(reserve_zero_)
        plut_.push_back(0x0000);

      for(const auto &bp : bases)
        {
          const u8 idx = static_cast<u8>(plut_.size());
          plut_.push_back(uniq[bp.first]);
          color_to_idx_[uniq[bp.first]] = idx;
          if(bp.second >= 0)
            color_to_idx_[uniq[bp.second]] = static_cast<u8>(0x20u | idx);
        }

      // On Sanyo TRY hardware: lower 16 bits = PMODE 0 (bit5=0), upper 16 bits = PMODE 1 (bit5=1).
      ppmpc_ = ((static_cast<u32>(p1_half) << 16) | 0x1F00u);
      return true;
    }

  return false;
}

static
u16
rep8_pdc0_to_rgb0555(const u8 rgb332_)
{
  const u16 r3 = ((rgb332_ >> 5) & 0x7);
  const u16 g3 = ((rgb332_ >> 2) & 0x7);
  const u16 b2 = ((rgb332_ >> 0) & 0x3);
  const u16 r5 = ((r3 << 2) | (r3 >> 1));
  const u16 g5 = ((g3 << 2) | (g3 >> 1));
  const u16 b5 = ((b2 << 3) | (b2 << 1) | (b2 & 1));

  return static_cast<u16>((r5 << 10) | (g5 << 5) | b5);
}

bool
convert::is_lossless_rgb332_rep8(const Bitmap &bitmap_)
{
  for(size_t y = 0; y < bitmap_.h; ++y)
    {
      for(size_t x = 0; x < bitmap_.w; ++x)
        {
          const RGBA8888 *p = bitmap_.xy(x,y);

          if(p->a == 0)
            continue;

          const u16 c = RGBA8888Converter::to_rgb0555(p);
          const u8 c8 = RGBA8888Converter::to_rgb332(p);

          if(::rep8_pdc0_to_rgb0555(c8) != c)
            return false;
        }
    }

  return true;
}

static
bool
build_amv8_plut_mode(const Bitmap                     &bitmap_,
                     const bool                        reserve_zero_,
                     const bool                        dual_df16_,
                     PLUT                             &plut_,
                     std::unordered_map<u16, u8>      &color_to_byte_,
                     u32                              &ppmpc_)
{
  std::bitset<32768> seen;
  std::vector<u16> uniq;

  for(size_t y = 0; y < bitmap_.h; ++y)
    {
      for(size_t x = 0; x < bitmap_.w; ++x)
        {
          const RGBA8888 *p = bitmap_.xy(x,y);
          if(p->a == 0)
            continue;

          const u16 c = (RGBA8888Converter::to_rgb0555(p) & 0x7FFF);
          if(reserve_zero_ && (c == 0))
            return false;
          if(!seen.test(c))
            {
              seen.set(c);
              uniq.push_back(c);
              if(uniq.size() > 256)
                return false;
            }
        }
    }

  if((uniq.size() <= 32) || (uniq.size() > 256))
    return false;

  const size_t max_bases = (reserve_zero_ ? 31 : 32);
  std::bitset<32768> is_cand;
  std::vector<u16> cands;

  auto add_cand = [&](const u16 c_)
  {
    const u16 v = (c_ & 0x7FFF);
    if(!is_cand.test(v))
      {
        is_cand.set(v);
        cands.push_back(v);
      }
  };

  for(const u16 c : uniq)
    add_cand(c);

  auto add_interval_cands = [&](const u16 c_, const u32 denom_, const u32 max_m_)
  {
    const u32 r = ((c_ >> 10) & 0x1F);
    const u32 g = ((c_ >>  5) & 0x1F);
    const u32 b = ((c_ >>  0) & 0x1F);

    for(u32 m = 1; m <= max_m_; ++m)
      {
        const u32 r_lo = (((r * denom_) + m - 1u) / m);
        const u32 g_lo = (((g * denom_) + m - 1u) / m);
        const u32 b_lo = (((b * denom_) + m - 1u) / m);
        const u32 r_hi = std::min<u32>(31u,(((r + 1u) * denom_) - 1u) / m);
        const u32 g_hi = std::min<u32>(31u,(((g + 1u) * denom_) - 1u) / m);
        const u32 b_hi = std::min<u32>(31u,(((b + 1u) * denom_) - 1u) / m);

        if((r_lo > r_hi) || (g_lo > g_hi) || (b_lo > b_hi))
          continue;

        add_cand(static_cast<u16>((r_lo << 10) | (g_lo << 5) | b_lo));
        add_cand(static_cast<u16>((r_hi << 10) | (g_hi << 5) | b_hi));
        add_cand(static_cast<u16>((((r_lo + r_hi) / 2u) << 10) |
                                  (((g_lo + g_hi) / 2u) << 5) |
                                  ((b_lo + b_hi) / 2u)));
      }
  };

  for(const u16 c : uniq)
    {
      add_interval_cands(c,8u,7u);
      if(dual_df16_)
        add_interval_cands(c,16u,8u);
    }

  std::vector<bool> covered(uniq.size(),false);
  size_t remaining = uniq.size();
  bool used_df16 = false;

  plut_.clear();
  color_to_byte_.clear();
  if(reserve_zero_)
    plut_.push_back(0x0000);

  while((remaining > 0) && (plut_.size() < (reserve_zero_ ? (max_bases + 1) : max_bases)))
    {
      u16 best_base = 0;
      u32 best_shift = 3u;
      size_t best_count = 0;
      bool best_in_uniq = false;

      const u32 max_shift = (dual_df16_ ? 4u : 3u);
      for(const u16 base : cands)
        {
          if(reserve_zero_ && (base == 0))
            continue;

          for(u32 shift = 3u; shift <= max_shift; ++shift)
            {
              size_t count = 0;
              u16 outs[8];

              for(u32 m = 1; m <= 8; ++m)
                outs[m - 1] = ::amv8_scale_rgb0555(base,m,shift);

              for(size_t i = 0; i < uniq.size(); ++i)
                {
                  if(covered[i])
                    continue;
                  const u16 target = uniq[i];
                  for(u32 m = 0; m < 8; ++m)
                    {
                      if(outs[m] == target)
                        {
                          ++count;
                          break;
                        }
                    }
                }

              const bool in_uniq = ((shift == 3u) && seen.test(base));
              if((count > best_count) ||
                 ((count == best_count) && (shift < best_shift)) ||
                 ((count == best_count) && (shift == best_shift) && in_uniq && !best_in_uniq))
                {
                  best_count = count;
                  best_base = base;
                  best_shift = shift;
                  best_in_uniq = in_uniq;
                }
            }
        }

      if(best_count == 0)
        return false;

      if(best_shift == 4u)
        used_df16 = true;

      const u8 idx = static_cast<u8>(plut_.size());
      plut_.push_back((best_shift == 4u) ? static_cast<u16>(best_base | 0x8000u) : best_base);
      for(size_t i = 0; i < uniq.size(); ++i)
        {
          if(covered[i])
            continue;
          const u16 target = uniq[i];
          for(int m = 8; m >= 1; --m)
            {
              if(::amv8_scale_rgb0555(best_base,static_cast<u32>(m),best_shift) == target)
                {
                  const u8 byte_val = static_cast<u8>(((m - 1) << 5) | idx);
                  if(reserve_zero_ && (byte_val == 0))
                    return false;
                  color_to_byte_[target] = byte_val;
                  covered[i] = true;
                  --remaining;
                  break;
                }
            }
        }
    }

  if(remaining != 0)
    return false;

  // Hardware-verified on Sanyo TRY: lower 16 bits = PMODE 0 (bit15=0 -> m/8),
  // upper 16 bits = PMODE 1 (bit15=1 -> m/16).
  ppmpc_ = (used_df16 ? 0x3C003F00u : 0x3F003F00u);
  return true;
}

static
bool
build_amv8_plut(const Bitmap                     &bitmap_,
                const bool                        reserve_zero_,
                const bool                        allow_dual_pmode_,
                PLUT                             &plut_,
                std::unordered_map<u16, u8>      &color_to_byte_,
                u32                              &ppmpc_)
{
  if(::build_amv8_plut_mode(bitmap_,reserve_zero_,false,plut_,color_to_byte_,ppmpc_))
    return true;

  if(allow_dual_pmode_)
    return ::build_amv8_plut_mode(bitmap_,reserve_zero_,true,plut_,color_to_byte_,ppmpc_);

  return false;
}

static
bool
reserve_zero_plut_entry(const int bpp_,
                        PLUT     &plut_)
{
  for(size_t i = 0; i < plut_.size(); ++i)
    {
      if(plut_[i] == 0)
        {
          if(i != 0)
            {
              plut_.erase(plut_.begin() + i);
              plut_.insert(plut_.begin(),0);
            }

          return true;
        }
    }

  if(plut_.size() >= static_cast<size_t>(::coded_colors(bpp_)))
    return false;

  plut_.insert(plut_.begin(),0);
  return true;
}

bool
convert::bitmap_to_uncoded_unpacked_linear_8bpp(const Bitmap &bitmap_,
                                                ByteVec      &pdat_,
                                                const bool    allow_zero_transparency_)
{
  u8 rgb;
  const size_t w = bitmap_.w;
  const size_t h = bitmap_.h;
  const RGBA8888Converter pc(BPP_8);
  const bool use_zero =
    (allow_zero_transparency_ && ::can_use_unpacked_zero_transparency(bitmap_,pc));
  VecRW pdat;

  pdat_.clear();
  // Approximate. VecRW will manage the size as needed.
  pdat_.reserve(std::max<size_t>(w * sizeof(u8),2 * BYTES_PER_WORD) * h);
  pdat.reset(&pdat_);

  for(size_t y = 0; y < h; y++)
    {
      const size_t row_start = pdat_.size();

      for(size_t x = 0; x < w; x++)
        {
          const RGBA8888 *p = bitmap_.xy(x,y);

          rgb = ((use_zero && (p->a == 0)) ? 0 : RGBA8888Converter::to_rgb332(p));

          pdat.u8(rgb);
        }

      pdat.skip_to_4byte_boundary();
      while((pdat_.size() - row_start) < (2 * BYTES_PER_WORD))
        pdat.u8(0);
    }

  return use_zero;
}

bool
convert::bitmap_to_uncoded_unpacked_linear_16bpp(const Bitmap &bitmap_,
                                                 ByteVec      &pdat_,
                                                 const bool    allow_zero_transparency_)
{
  u16 rgb;
  const size_t w = bitmap_.w;
  const size_t h = bitmap_.h;
  const RGBA8888Converter pc(BPP_16);
  const bool use_zero =
    (allow_zero_transparency_ && ::can_use_unpacked_zero_transparency(bitmap_,pc));
  VecRW pdat;

  pdat_.clear();
  // Approximate. VecRW will manage the size as needed.
  pdat_.reserve(std::max<size_t>(w * sizeof(u16),2 * BYTES_PER_WORD) * h);
  pdat.reset(&pdat_);

  for(size_t y = 0; y < h; y++)
    {
      const size_t row_start = pdat_.size();

      for(size_t x = 0; x < w; x++)
        {
          const RGBA8888 *p = bitmap_.xy(x,y);

          rgb = ((use_zero && (p->a == 0)) ? 0 : RGBA8888Converter::to_rgb0555(p));

          pdat.u16be(rgb);
        }

      pdat.skip_to_4byte_boundary();
      while((pdat_.size() - row_start) < (2 * BYTES_PER_WORD))
        pdat.u8(0);
    }

  return use_zero;
}

bool
convert::bitmap_to_uncoded_unpacked_lrform_16bpp(const Bitmap &bitmap_,
                                                 ByteVec      &pdat_,
                                                 const bool    allow_zero_transparency_)
{
  size_t w;
  size_t h;
  VecRW pdat;
  u16 rgb;
  const RGBA8888Converter pc(BPP_16);

  // LRForm height must be an even number of rows so truncate if odd.
  w = bitmap_.w;
  h = (bitmap_.h & ~static_cast<size_t>(0x1));

  const bool use_zero =
    (allow_zero_transparency_ && ::can_use_unpacked_zero_transparency(bitmap_,pc,h));

  pdat_.clear();
  // Approximate. VecRW will manage the size as needed.
  pdat_.reserve(w * h * sizeof(u16));
  pdat.reset(&pdat_);

  for(size_t y = 0; y < h; y += 2)
    {
      for(size_t x = 0; x < w; x++)
        {
          const RGBA8888 *lp = bitmap_.xy(x,y+0);
          rgb = ((use_zero && (lp->a == 0)) ? 0 : RGBA8888Converter::to_rgb0555(lp));
          pdat.u16be(rgb);

          const RGBA8888 *rp = bitmap_.xy(x,y+1);
          rgb = ((use_zero && (rp->a == 0)) ? 0 : RGBA8888Converter::to_rgb0555(rp));
          pdat.u16be(rgb);
        }

      pdat.skip_to_4byte_boundary();
    }

  return use_zero;
}

bool
convert::bitmap_to_uncoded_packed_linear_8bpp(const Bitmap &bitmap_,
                                              ByteVec      &pdat_,
                                              const bool    allow_zero_transparency_,
                                              const bool    prefer_speed_,
                                              const bool    optimize_slack_)
{
  RGBA8888Converter pc(BPP_8);

  return CelPacker::pack(bitmap_,pc,pdat_,allow_zero_transparency_,prefer_speed_,optimize_slack_);
}

bool
convert::bitmap_to_uncoded_packed_linear_16bpp(const Bitmap &bitmap_,
                                               ByteVec      &pdat_,
                                               const bool    allow_zero_transparency_,
                                               const bool    prefer_speed_,
                                               const bool    optimize_slack_)
{
  RGBA8888Converter pc(BPP_16);

  return CelPacker::pack(bitmap_,pc,pdat_,allow_zero_transparency_,prefer_speed_,optimize_slack_);
}

static
bool
bitmap_to_coded_unpacked_linear_Xbpp(const Bitmap &bitmap_,
                                     const u8      bpp_,
                                     ByteVec      &pdat_,
                                     PLUT         &plut_,
                                     const bool    allow_zero_transparency_,
                                     u32          *custom_ppmpc_     = nullptr,
                                     const bool    allow_dual_pmode_ = false)
{
  BitStreamWriter bs;
  bool use_zero = false;
  std::unordered_map<u16, u8> custom_map;
  bool use_custom_map = false;
  u32 ppmpc = PPMP_OPAQUE;

  if(custom_ppmpc_ != nullptr)
    *custom_ppmpc_ = 0;

  if((bpp_ == BPP_6) &&
     allow_dual_pmode_ &&
     !bitmap_.has("external-palette") &&
     (::count_rgb0555_colors(bitmap_) > 32))
    {
      if(allow_zero_transparency_ && bitmap_.has_transparent() &&
         ::build_dual_pmode_6bpp(bitmap_,true,plut_,custom_map,ppmpc))
        {
          use_custom_map = true;
          use_zero = true;
        }
      else if(::build_dual_pmode_6bpp(bitmap_,false,plut_,custom_map,ppmpc))
        {
          use_custom_map = true;
        }
      else
        {
          ::check_coded_colors(bitmap_,bpp_);
        }
    }
  else if((bpp_ == BPP_8) &&
          !bitmap_.has("external-palette") &&
          (::count_rgb0555_colors(bitmap_) > 32))
    {
      if(allow_zero_transparency_ && bitmap_.has_transparent() &&
         ::build_amv8_plut(bitmap_,true,allow_dual_pmode_,plut_,custom_map,ppmpc))
        {
          use_custom_map = true;
          use_zero = true;
        }
      else if(::build_amv8_plut(bitmap_,false,allow_dual_pmode_,plut_,custom_map,ppmpc))
        {
          use_custom_map = true;
        }
      else
        {
          ::check_coded_colors(bitmap_,bpp_);
        }
    }
  else
    {
      ::load_or_build_plut(bitmap_,bpp_,plut_);
    }

  if(!use_custom_map && allow_zero_transparency_ && bitmap_.has_transparent())
    {
      PLUT zero_plut = plut_;
      const bool can_try =
        (bitmap_.has("external-palette") ?
         (!zero_plut.empty() && (zero_plut[0] == 0)) :
         ::reserve_zero_plut_entry(bpp_,zero_plut));

      if(can_try)
        {
          RGBA8888Converter zero_pc(bpp_,zero_plut);

          if(::can_use_unpacked_zero_transparency(bitmap_,zero_pc))
            {
              plut_ = std::move(zero_plut);
              use_zero = true;
            }
        }
    }

  if(use_custom_map && (custom_ppmpc_ != nullptr))
    *custom_ppmpc_ = ppmpc;

  resize_pdat(bitmap_.w,bitmap_.h,bpp_,pdat_);
  bs.reset(pdat_);

  for(size_t y = 0; y < bitmap_.h; y++)
    {
      u64 start;

      start = bs.tell();
      for(size_t x = 0; x < bitmap_.w; x++)
        {
          u16 color;
          const RGBA8888 *p = bitmap_.xy(x,y);

          if(use_zero && (p->a == 0))
            {
              color = 0;
            }
          else if(use_custom_map)
            {
              color = custom_map.at(RGBA8888Converter::to_rgb0555(p));
            }
          else
            {
              color = RGBA8888Converter::to_rgb0555(p);
              color = plut_.lookup(color);
            }

          bs.write(bpp_,color);
        }

      bs.skip_to_32bit_boundary();
      // Due to pipelining of the CEL engine the WOFFSET value is
      // words in a row minus 2. So we must pad a row if less than 8
      // bytes (2 words.)
      // https://3dodev.com/documentation/development/opera/pf25/ppgfldr/ggsfldr/gpgfldr/5gpge#the_woffset_value
      if((bs.tell() - start) < (2 * BITS_PER_WORD))
        bs.write(((2 * BITS_PER_WORD) - (bs.tell() - start)),0);
    }

  return use_zero;
}

bool
convert::bitmap_to_coded_unpacked_linear_1bpp(const Bitmap &bitmap_,
                                              ByteVec      &pdat_,
                                              PLUT         &plut_,
                                              const bool    allow_zero_transparency_)
{
  return ::bitmap_to_coded_unpacked_linear_Xbpp(bitmap_,BPP_1,pdat_,plut_,allow_zero_transparency_);
}

bool
convert::bitmap_to_coded_unpacked_linear_2bpp(const Bitmap &bitmap_,
                                              ByteVec      &pdat_,
                                              PLUT         &plut_,
                                              const bool    allow_zero_transparency_)
{
  return ::bitmap_to_coded_unpacked_linear_Xbpp(bitmap_,BPP_2,pdat_,plut_,allow_zero_transparency_);
}

bool
convert::bitmap_to_coded_unpacked_linear_4bpp(const Bitmap &bitmap_,
                                              ByteVec      &pdat_,
                                              PLUT         &plut_,
                                              const bool    allow_zero_transparency_)
{
  return ::bitmap_to_coded_unpacked_linear_Xbpp(bitmap_,BPP_4,pdat_,plut_,allow_zero_transparency_);
}

bool
convert::bitmap_to_coded_unpacked_linear_6bpp(const Bitmap &bitmap_,
                                              ByteVec      &pdat_,
                                              PLUT         &plut_,
                                              const bool    allow_zero_transparency_,
                                              u32          *custom_ppmpc_,
                                              const bool    allow_dual_pmode_)
{
  return ::bitmap_to_coded_unpacked_linear_Xbpp(bitmap_,BPP_6,pdat_,plut_,allow_zero_transparency_,custom_ppmpc_,allow_dual_pmode_);
}

bool
convert::bitmap_to_coded_unpacked_linear_8bpp(const Bitmap &bitmap_,
                                              ByteVec      &pdat_,
                                              PLUT         &plut_,
                                              const bool    allow_zero_transparency_,
                                              u32          *custom_ppmpc_,
                                              const bool    allow_dual_pmode_)
{
  return ::bitmap_to_coded_unpacked_linear_Xbpp(bitmap_,BPP_8,pdat_,plut_,allow_zero_transparency_,custom_ppmpc_,allow_dual_pmode_);
}

bool
convert::bitmap_to_coded_unpacked_linear_16bpp(const Bitmap &bitmap_,
                                               ByteVec      &pdat_,
                                               PLUT         &plut_,
                                               const bool    allow_zero_transparency_)
{
  return ::bitmap_to_coded_unpacked_linear_Xbpp(bitmap_,BPP_16,pdat_,plut_,allow_zero_transparency_);
}

static
bool
bitmap_to_coded_packed_linear_Xbpp(const Bitmap &bitmap_,
                                   const int     bpp_,
                                   ByteVec      &pdat_,
                                   PLUT         &plut_,
                                   const bool    allow_zero_transparency_,
                                   const bool    prefer_speed_,
                                   u32          *custom_ppmpc_     = nullptr,
                                   const bool    optimize_slack_   = true,
                                   const bool    allow_dual_pmode_ = false)
{
  if(custom_ppmpc_ != nullptr)
    *custom_ppmpc_ = 0;

  auto pick_zero_vs_reg = [&](const ByteVec &reg_pdat_,
                              const ByteVec &zero_pdat_) -> bool
  {
    if(prefer_speed_)
      return (CelPacker::estimate_madam_cost(zero_pdat_,bpp_,bitmap_.h,true) <
              CelPacker::estimate_madam_cost(reg_pdat_,bpp_,bitmap_.h,false));
    return (zero_pdat_.size() < reg_pdat_.size());
  };

  if(((bpp_ == BPP_6) && allow_dual_pmode_) || (bpp_ == BPP_8))
    {
      if(!bitmap_.has("external-palette") &&
         (::count_rgb0555_colors(bitmap_) > 32))
        {
          PLUT reg_plut;
          std::unordered_map<u16, u8> reg_map;
          u32 reg_ppmpc = 0;
          const bool got_reg =
            ((bpp_ == BPP_6) ?
             ::build_dual_pmode_6bpp(bitmap_,false,reg_plut,reg_map,reg_ppmpc) :
             ::build_amv8_plut(bitmap_,false,allow_dual_pmode_,reg_plut,reg_map,reg_ppmpc));

          if(got_reg)
            {
              PLUT zero_plut;
              std::unordered_map<u16, u8> zero_map;
              u32 zero_ppmpc = 0;
              const bool can_try_zero =
                (allow_zero_transparency_ &&
                 ((bpp_ == BPP_6) ?
                  ::build_dual_pmode_6bpp(bitmap_,true,zero_plut,zero_map,zero_ppmpc) :
                  ::build_amv8_plut(bitmap_,true,allow_dual_pmode_,zero_plut,zero_map,zero_ppmpc)));

              RGBA8888Converter reg_pc(bpp_,reg_plut,&reg_map);
              if(!can_try_zero)
                {
                  CelPacker::pack(bitmap_,reg_pc,pdat_,false,prefer_speed_,optimize_slack_);
                  plut_ = std::move(reg_plut);
                  if(custom_ppmpc_ != nullptr)
                    *custom_ppmpc_ = reg_ppmpc;
                  return false;
                }

              ByteVec zero_pdat;
              RGBA8888Converter zero_pc(bpp_,zero_plut,&zero_map);
              CelPacker::pack(bitmap_,reg_pc,pdat_,false,prefer_speed_,false);
              const bool use_zero =
                (CelPacker::pack_zero_transparency(bitmap_,zero_pc,zero_pdat,false) &&
                 pick_zero_vs_reg(pdat_,zero_pdat));

              if(use_zero)
                {
                  if(optimize_slack_)
                    CelPacker::pack_zero_transparency(bitmap_,zero_pc,pdat_,true);
                  else
                    pdat_ = std::move(zero_pdat);
                  plut_ = std::move(zero_plut);
                  if(custom_ppmpc_ != nullptr)
                    *custom_ppmpc_ = zero_ppmpc;
                  return true;
                }

              if(optimize_slack_)
                CelPacker::pack(bitmap_,reg_pc,pdat_,false,prefer_speed_,true);
              plut_ = std::move(reg_plut);
              if(custom_ppmpc_ != nullptr)
                *custom_ppmpc_ = reg_ppmpc;
              return false;
            }
        }
    }

  ::load_or_build_plut(bitmap_,bpp_,plut_);

  PLUT zero_plut;
  bool can_try_zero = false;
  if(allow_zero_transparency_ && (bpp_ < BPP_16))
    {
      zero_plut = plut_;
      can_try_zero =
        (bitmap_.has("external-palette") ?
         (!zero_plut.empty() && (zero_plut[0] == 0)) :
         ::reserve_zero_plut_entry(bpp_,zero_plut));
    }

  RGBA8888Converter regular_pc(bpp_,plut_);
  if(!can_try_zero)
    {
      CelPacker::pack(bitmap_,regular_pc,pdat_,false,prefer_speed_,optimize_slack_);
      return false;
    }

  ByteVec zero_pdat;
  RGBA8888Converter zero_pc(bpp_,zero_plut);
  CelPacker::pack(bitmap_,regular_pc,pdat_,false,prefer_speed_,false);
  const bool use_zero =
    (CelPacker::pack_zero_transparency(bitmap_,zero_pc,zero_pdat,false) &&
     pick_zero_vs_reg(pdat_,zero_pdat));

  if(use_zero)
    {
      if(optimize_slack_)
        CelPacker::pack_zero_transparency(bitmap_,zero_pc,pdat_,true);
      else
        pdat_ = std::move(zero_pdat);
      plut_ = std::move(zero_plut);
      return true;
    }

  if(optimize_slack_)
    CelPacker::pack(bitmap_,regular_pc,pdat_,false,prefer_speed_,true);
  return false;
}

bool
convert::bitmap_to_coded_packed_linear_1bpp(const Bitmap &bitmap_,
                                            ByteVec      &pdat_,
                                            PLUT         &plut_,
                                            const bool    allow_zero_transparency_,
                                            const bool    prefer_speed_,
                                            const bool    optimize_slack_)
{
  return ::bitmap_to_coded_packed_linear_Xbpp(bitmap_,BPP_1,pdat_,plut_,allow_zero_transparency_,prefer_speed_,nullptr,optimize_slack_);
}

bool
convert::bitmap_to_coded_packed_linear_2bpp(const Bitmap &bitmap_,
                                            ByteVec      &pdat_,
                                            PLUT         &plut_,
                                            const bool    allow_zero_transparency_,
                                            const bool    prefer_speed_,
                                            const bool    optimize_slack_)
{
  return ::bitmap_to_coded_packed_linear_Xbpp(bitmap_,BPP_2,pdat_,plut_,allow_zero_transparency_,prefer_speed_,nullptr,optimize_slack_);
}

bool
convert::bitmap_to_coded_packed_linear_4bpp(const Bitmap &bitmap_,
                                            ByteVec      &pdat_,
                                            PLUT         &plut_,
                                            const bool    allow_zero_transparency_,
                                            const bool    prefer_speed_,
                                            const bool    optimize_slack_)
{
  return ::bitmap_to_coded_packed_linear_Xbpp(bitmap_,BPP_4,pdat_,plut_,allow_zero_transparency_,prefer_speed_,nullptr,optimize_slack_);
}

bool
convert::bitmap_to_coded_packed_linear_6bpp(const Bitmap &bitmap_,
                                            ByteVec      &pdat_,
                                            PLUT         &plut_,
                                            const bool    allow_zero_transparency_,
                                            const bool    prefer_speed_,
                                            u32          *custom_ppmpc_,
                                            const bool    optimize_slack_,
                                            const bool    allow_dual_pmode_)
{
  return ::bitmap_to_coded_packed_linear_Xbpp(bitmap_,BPP_6,pdat_,plut_,allow_zero_transparency_,prefer_speed_,custom_ppmpc_,optimize_slack_,allow_dual_pmode_);
}

bool
convert::bitmap_to_coded_packed_linear_8bpp(const Bitmap &bitmap_,
                                            ByteVec      &pdat_,
                                            PLUT         &plut_,
                                            const bool    allow_zero_transparency_,
                                            const bool    prefer_speed_,
                                            u32          *custom_ppmpc_,
                                            const bool    optimize_slack_,
                                            const bool    allow_dual_pmode_)
{
  return ::bitmap_to_coded_packed_linear_Xbpp(bitmap_,BPP_8,pdat_,plut_,allow_zero_transparency_,prefer_speed_,custom_ppmpc_,optimize_slack_,allow_dual_pmode_);
}

bool
convert::bitmap_to_coded_packed_linear_16bpp(const Bitmap &bitmap_,
                                             ByteVec      &pdat_,
                                             PLUT         &plut_,
                                             const bool    allow_zero_transparency_,
                                             const bool    prefer_speed_,
                                             const bool    optimize_slack_)
{
  return ::bitmap_to_coded_packed_linear_Xbpp(bitmap_,BPP_16,pdat_,plut_,allow_zero_transparency_,prefer_speed_,nullptr,optimize_slack_);
}

void
convert::uncoded_unpacked_lrform_16bpp_to_bitmap(cPDAT   pdat_,
                                                 Bitmap &bitmap_)
{
  size_t i;
  u8 hb,lb;
  PixelWriter pwl;
  PixelWriter pwr;

  const size_t required = (bitmap_.w * bitmap_.h * sizeof(u16));
  if(pdat_.size() < required)
    throw fmt::exception("LRFORM PDAT is truncated: {} < {}",pdat_.size(),required);

  i = 0;
  pwl.reset(bitmap_);
  pwr.reset(bitmap_);
  for(size_t y = 0; y < bitmap_.h;)
    {
      pwl.move_y(y++);
      pwr.move_y(y++);
      for(size_t x = 0; x < bitmap_.w; x++)
        {
          hb = pdat_[i++];
          lb = pdat_[i++];
          pwl.write_0555(hb,lb);

          hb = pdat_[i++];
          lb = pdat_[i++];
          pwr.write_0555(hb,lb);
        }
    }
}

void
convert::uncoded_unpacked_linear_8bpp_to_bitmap(cPDAT   pdat_,
                                                Bitmap &bitmap_)
{
  ByteReader br;
  PixelWriter pw;

  br.reset(pdat_);
  pw.reset(bitmap_);
  for(size_t y = 0; y < bitmap_.h; y++)
    {
      const size_t row_start = br.tell();

      for(size_t x = 0; x < bitmap_.w; x++)
        {
          u32 p;

          p = br.u8();

          pw.write_332(p);
        }

      br.skip_to_4byte_boundary();
      if((br.tell() - row_start) < (2 * BYTES_PER_WORD))
        br.seek(row_start + (2 * BYTES_PER_WORD));
    }
}

void
convert::uncoded_unpacked_linear_rep8_8bpp_to_bitmap(cPDAT   pdat_,
                                                     Bitmap &bitmap_)
{
  ByteReader br;
  PixelWriter pw;

  br.reset(pdat_);
  pw.reset(bitmap_);
  for(size_t y = 0; y < bitmap_.h; y++)
    {
      const size_t row_start = br.tell();

      for(size_t x = 0; x < bitmap_.w; x++)
        {
          u32 p;

          p = br.u8();

          pw.write_rep8_332(p);
        }

      br.skip_to_4byte_boundary();
      if((br.tell() - row_start) < (2 * BYTES_PER_WORD))
        br.seek(row_start + (2 * BYTES_PER_WORD));
    }
}

void
convert::uncoded_unpacked_linear_16bpp_to_bitmap(cPDAT   pdat_,
                                                 Bitmap &bitmap_)
{
  ByteReader br;
  PixelWriter pw;

  br.reset(pdat_);
  pw.reset(bitmap_);
  for(size_t y = 0; y < bitmap_.h; y++)
    {
      const size_t row_start = br.tell();

      for(size_t x = 0; x < bitmap_.w; x++)
        {
          u32 p;

          p = br.u16be();

          pw.write_uncoded_16bpp(p);
        }

      br.skip_to_4byte_boundary();
      if((br.tell() - row_start) < (2 * BYTES_PER_WORD))
        br.seek(row_start + (2 * BYTES_PER_WORD));
    }
}

template<typename PW>
static
void
unpack_row(BitStreamReader &bs_,
           PW              &pw_,
           const u32        bpp_)
{
  u8 type;
  u32 pixel;
  u32 count;

  do
    {
      type = bs_.read(DATA_PACKET_DATA_TYPE_SIZE);
      switch(type)
        {
        case PACK_LITERAL:
          {
            const size_t remaining = pw_.row_pixels_remaining();

            count = bs_.read(DATA_PACKET_PIXEL_COUNT_SIZE) + 1;
            for(size_t i = 0; i < count && i < remaining; i++)
              {
                pixel = bs_.read(bpp_);
                pw_.write(pixel);
              }
          }
          break;
        case PACK_TRANSPARENT:
          {
            const size_t remaining = pw_.row_pixels_remaining();

            count = bs_.read(DATA_PACKET_PIXEL_COUNT_SIZE) + 1;
            pw_.write_transparent(std::min<size_t>(count,remaining));
          }
          break;
        case PACK_PACKED:
          {
            const size_t remaining = pw_.row_pixels_remaining();

            count = bs_.read(DATA_PACKET_PIXEL_COUNT_SIZE) + 1;
            pixel = bs_.read(bpp_);
            for(u32 i = 0; i < count && i < remaining; i++)
              pw_.write(pixel);
          }
          break;
        case PACK_EOL:
          break;
        }
    } while((type != PACK_EOL) && !pw_.row_filled());
}

static
std::size_t
calc_offset_width(const std::size_t bpp_)
{
  switch(bpp_)
    {
    case BPP_1:
    case BPP_2:
    case BPP_4:
    case BPP_6:
      return 8;
    case BPP_8:
    case BPP_16:
      return 16;
    }

  throw fmt::exception("invalid bpp: {}",bpp_);
}

static
void
uncoded_packed_linear_Xbpp_to_bitmap(cPDAT        pdat_,
                                     Bitmap      &bitmap_,
                                     const u32    bpp_,
                                     const bool   rep8_ = false)
{
  PixelWriter pw;
  std::size_t offset;
  std::size_t offset_width;
  BitStreamReader bs(pdat_);

  offset = 0;
  offset_width = ::calc_offset_width(bpp_);
  pw.reset(bitmap_,bpp_,rep8_);
  for(size_t y = 0; y < bitmap_.h; y++)
    {
      if((offset * BITS_PER_BYTE) >= bs.size())
        throw fmt::exception("attempted out of bound read - {} {}:{}",
                             __FILE__,__FUNCTION__,__LINE__);

      bs.seek(offset * BITS_PER_BYTE);
      pw.move_y(y);

      offset += ((bs.read(offset_width) + 2) * BYTES_PER_WORD);

      ::unpack_row(bs,pw,bpp_);
    }
}

void
convert::uncoded_packed_linear_16bpp_to_bitmap(cPDAT   pdat_,
                                               Bitmap &bitmap_)
{
  ::uncoded_packed_linear_Xbpp_to_bitmap(pdat_,bitmap_,BPP_16);
}

void
convert::uncoded_packed_linear_8bpp_to_bitmap(cPDAT      pdat_,
                                              Bitmap    &bitmap_,
                                              const bool rep8_)
{
  ::uncoded_packed_linear_Xbpp_to_bitmap(pdat_,bitmap_,BPP_8,rep8_);
}

static
void
coded_packed_linear_to_bitmap(const u32   bpp_,
                              cPDAT       pdat_,
                              const PLUT &plut_,
                              const u8    pluta_,
                              Bitmap     &bitmap_,
                              const u32   pixc_      = PPMP_OPAQUE,
                              const u32   ccb_flags_ = 0)
{
  PixelWriter pw;
  std::size_t offset;
  std::size_t offset_width;
  BitStreamReader bs(pdat_);

  offset = 0;
  offset_width = calc_offset_width(bpp_);
  pw.reset(bitmap_,plut_,pluta_,bpp_,pixc_,ccb_flags_);
  for(size_t y = 0; y < bitmap_.h; y++)
    {
      if((offset * BITS_PER_BYTE) >= bs.size())
        throw fmt::exception("attempted out of bound read - {} {}:{}",
                             __FILE__,__FUNCTION__,__LINE__);


      bs.seek(offset * BITS_PER_BYTE);
      pw.move_y(y);

      offset += ((bs.read(offset_width) + 2) * BYTES_PER_WORD);

      ::unpack_row(bs,pw,bpp_);
    }
}

void
convert::coded_packed_linear_1bpp_to_bitmap(cPDAT          pdat_,
                                            const PLUT    &plut_,
                                            const u8  pluta_,
                                            Bitmap        &bitmap_)
{
  ::coded_packed_linear_to_bitmap(1,pdat_,plut_,pluta_,bitmap_);
}

void
convert::coded_packed_linear_2bpp_to_bitmap(cPDAT          pdat_,
                                            const PLUT    &plut_,
                                            const u8  pluta_,
                                            Bitmap        &bitmap_)
{
  ::coded_packed_linear_to_bitmap(2,pdat_,plut_,pluta_,bitmap_);
}

void
convert::coded_packed_linear_4bpp_to_bitmap(cPDAT          pdat_,
                                            const PLUT    &plut_,
                                            const u8  pluta_,
                                            Bitmap        &bitmap_)
{
  ::coded_packed_linear_to_bitmap(4,pdat_,plut_,pluta_,bitmap_);
}

void
convert::coded_packed_linear_6bpp_to_bitmap(cPDAT       pdat_,
                                            const PLUT &plut_,
                                            const u8    pluta_,
                                            Bitmap     &bitmap_,
                                            const u32   pixc_,
                                            const u32   ccb_flags_)
{
  ::coded_packed_linear_to_bitmap(6,pdat_,plut_,pluta_,bitmap_,pixc_,ccb_flags_);
}

void
convert::coded_packed_linear_8bpp_to_bitmap(cPDAT       pdat_,
                                            const PLUT &plut_,
                                            const u32   pdv0_,
                                            Bitmap     &bitmap_,
                                            const u32   pdv1_,
                                            const u32   ccb_flags_)
{
  const u32 eff_pdv1 = ((pdv1_ == 0xFFFFFFFFu) ? pdv0_ : pdv1_);
  if((pdv0_ == 0) && (eff_pdv1 == 0))
    {
      ::coded_packed_linear_to_bitmap(8,pdat_,plut_,0,bitmap_,PPMP_OPAQUE,ccb_flags_);
      return;
    }

  PixelWriterCoded8bppAMV pw;
  u32 offset;
  u32 offset_width;
  BitStreamReader bs(pdat_);
  const u32 bpp = 8;

  offset = 0;
  offset_width = ::calc_offset_width(8);
  pw.init(bitmap_,plut_,pdv0_,eff_pdv1,ccb_flags_);
  for(u64 y = 0; y < bitmap_.h; y++)
    {
      if((offset * BITS_PER_BYTE) >= bs.size())
        throw fmt::exception("attempted out of bound read - {} {}:{}",
                             __FILE__,__FUNCTION__,__LINE__);


      bs.seek(offset * BITS_PER_BYTE);
      pw.move_y(y);

      offset += ((bs.read(offset_width) + 2) * BYTES_PER_WORD);

      ::unpack_row(bs,pw,bpp);
    }
}

void
convert::coded_packed_linear_16bpp_to_bitmap(cPDAT       pdat_,
                                             const PLUT &plut_,
                                             const u8    pluta_,
                                             Bitmap     &bitmap_,
                                             const u32   pixc_,
                                             const u32   ccb_flags_)
{
  ::coded_packed_linear_to_bitmap(16,pdat_,plut_,pluta_,bitmap_,pixc_,ccb_flags_);
}

static
void
coded_unpacked_linear_to_bitmap(const u32   bpp_,
                                cPDAT       pdat_,
                                const PLUT &plut_,
                                const u8    pluta_,
                                Bitmap     &bitmap_,
                                const u32   pixc_      = PPMP_OPAQUE,
                                const u32   ccb_flags_ = 0)
{
  u32 p;
  PixelWriter pw;
  BitStreamReader bs(pdat_);

  pw.reset(bitmap_,plut_,pluta_,bpp_,pixc_,ccb_flags_);
  for(size_t y = 0; y < bitmap_.h; y++)
    {
      const u64 row_start = bs.tell();

      for(size_t x = 0; x < bitmap_.w; x++)
        {
          p = bs.read(bpp_);

          pw.write(p);
        }

      bs.skip_to_32bit_boundary();
      if((bs.tell() - row_start) < (2 * BITS_PER_WORD))
        bs.seek(row_start + (2 * BITS_PER_WORD));
    }
}

void
convert::coded_unpacked_linear_1bpp_to_bitmap(cPDAT          pdat_,
                                              const PLUT    &plut_,
                                              const u8  pluta_,
                                              Bitmap        &bitmap_)
{
  ::coded_unpacked_linear_to_bitmap(1,pdat_,plut_,pluta_,bitmap_);
}

void
convert::coded_unpacked_linear_2bpp_to_bitmap(cPDAT          pdat_,
                                              const PLUT    &plut_,
                                              const u8  pluta_,
                                              Bitmap        &bitmap_)
{
  ::coded_unpacked_linear_to_bitmap(2,pdat_,plut_,pluta_,bitmap_);
}

void
convert::coded_unpacked_linear_4bpp_to_bitmap(cPDAT          pdat_,
                                              const PLUT    &plut_,
                                              const u8  pluta_,
                                              Bitmap        &bitmap_)
{
  ::coded_unpacked_linear_to_bitmap(4,pdat_,plut_,pluta_,bitmap_);
}

void
convert::coded_unpacked_linear_6bpp_to_bitmap(cPDAT       pdat_,
                                              const PLUT &plut_,
                                              const u8    pluta_,
                                              Bitmap     &bitmap_,
                                              const u32   pixc_,
                                              const u32   ccb_flags_)
{
  ::coded_unpacked_linear_to_bitmap(6,pdat_,plut_,pluta_,bitmap_,pixc_,ccb_flags_);
}

void
convert::coded_unpacked_linear_8bpp_to_bitmap(cPDAT       pdat_,
                                              const PLUT &plut_,
                                              const u32   pdv0_,
                                              Bitmap     &bitmap_,
                                              const u32   pdv1_,
                                              const u32   ccb_flags_)
{
  const u32 eff_pdv1 = ((pdv1_ == 0xFFFFFFFFu) ? pdv0_ : pdv1_);
  if((pdv0_ == 0) && (eff_pdv1 == 0))
    {
      ::coded_unpacked_linear_to_bitmap(8,pdat_,plut_,0,bitmap_,PPMP_OPAQUE,ccb_flags_);
      return;
    }

  u32 p;
  const u32 bpp = 8;
  BitStreamReader bs(pdat_);
  PixelWriterCoded8bppAMV pw;

  pw.init(bitmap_,plut_,pdv0_,eff_pdv1,ccb_flags_);
  for(size_t y = 0; y < bitmap_.h; y++)
    {
      const u64 row_start = bs.tell();

      for(size_t x = 0; x < bitmap_.w; x++)
        {
          p = bs.read(bpp);

          pw.write(p);
        }

      bs.skip_to_32bit_boundary();
      if((bs.tell() - row_start) < (2 * BITS_PER_WORD))
        bs.seek(row_start + (2 * BITS_PER_WORD));
    }
}

void
convert::coded_unpacked_linear_16bpp_to_bitmap(cPDAT       pdat_,
                                               const PLUT &plut_,
                                               const u8    pluta_,
                                               Bitmap     &bitmap_,
                                               const u32   pixc_,
                                               const u32   ccb_flags_)
{
  ::coded_unpacked_linear_to_bitmap(16,pdat_,plut_,pluta_,bitmap_,pixc_,ccb_flags_);
}

bool
convert::bitmap_to_cel(const Bitmap  &bitmap_,
                       const CelType &celtype_,
                       ByteVec       &pdat_,
                       PLUT          &plut_,
                       const bool     allow_zero_transparency_,
                       const bool     prefer_speed_,
                       u32           *custom_ppmpc_,
                       const bool     optimize_slack_,
                       const bool     allow_dual_pmode_)
{
  if(custom_ppmpc_ != nullptr)
    *custom_ppmpc_ = 0;

  switch(celtype_.switchable())
    {
    case (UNCODED|UNPACKED|LRFORM|BPP_16):
      return convert::bitmap_to_uncoded_unpacked_lrform_16bpp(bitmap_,pdat_,allow_zero_transparency_);

    case (UNCODED|UNPACKED|LINEAR|BPP_8):
      return convert::bitmap_to_uncoded_unpacked_linear_8bpp(bitmap_,pdat_,allow_zero_transparency_);
    case (UNCODED|UNPACKED|LINEAR|BPP_16):
      return convert::bitmap_to_uncoded_unpacked_linear_16bpp(bitmap_,pdat_,allow_zero_transparency_);

    case (UNCODED|PACKED|LINEAR|BPP_8):
      return convert::bitmap_to_uncoded_packed_linear_8bpp(bitmap_,pdat_,allow_zero_transparency_,prefer_speed_,optimize_slack_);
    case (UNCODED|PACKED|LINEAR|BPP_16):
      return convert::bitmap_to_uncoded_packed_linear_16bpp(bitmap_,pdat_,allow_zero_transparency_,prefer_speed_,optimize_slack_);

    case (CODED|UNPACKED|LINEAR|BPP_1):
      return convert::bitmap_to_coded_unpacked_linear_1bpp(bitmap_,pdat_,plut_,allow_zero_transparency_);
    case (CODED|UNPACKED|LINEAR|BPP_2):
      return convert::bitmap_to_coded_unpacked_linear_2bpp(bitmap_,pdat_,plut_,allow_zero_transparency_);
    case (CODED|UNPACKED|LINEAR|BPP_4):
      return convert::bitmap_to_coded_unpacked_linear_4bpp(bitmap_,pdat_,plut_,allow_zero_transparency_);
    case (CODED|UNPACKED|LINEAR|BPP_6):
      return convert::bitmap_to_coded_unpacked_linear_6bpp(bitmap_,pdat_,plut_,allow_zero_transparency_,custom_ppmpc_,allow_dual_pmode_);
    case (CODED|UNPACKED|LINEAR|BPP_8):
      return convert::bitmap_to_coded_unpacked_linear_8bpp(bitmap_,pdat_,plut_,allow_zero_transparency_,custom_ppmpc_,allow_dual_pmode_);
    case (CODED|UNPACKED|LINEAR|BPP_16):
      return convert::bitmap_to_coded_unpacked_linear_16bpp(bitmap_,pdat_,plut_,allow_zero_transparency_);

    case (CODED|PACKED|LINEAR|BPP_1):
      return convert::bitmap_to_coded_packed_linear_1bpp(bitmap_,pdat_,plut_,allow_zero_transparency_,prefer_speed_,optimize_slack_);
    case (CODED|PACKED|LINEAR|BPP_2):
      return convert::bitmap_to_coded_packed_linear_2bpp(bitmap_,pdat_,plut_,allow_zero_transparency_,prefer_speed_,optimize_slack_);
    case (CODED|PACKED|LINEAR|BPP_4):
      return convert::bitmap_to_coded_packed_linear_4bpp(bitmap_,pdat_,plut_,allow_zero_transparency_,prefer_speed_,optimize_slack_);
    case (CODED|PACKED|LINEAR|BPP_6):
      return convert::bitmap_to_coded_packed_linear_6bpp(bitmap_,pdat_,plut_,allow_zero_transparency_,prefer_speed_,custom_ppmpc_,optimize_slack_,allow_dual_pmode_);
    case (CODED|PACKED|LINEAR|BPP_8):
      return convert::bitmap_to_coded_packed_linear_8bpp(bitmap_,pdat_,plut_,allow_zero_transparency_,prefer_speed_,custom_ppmpc_,optimize_slack_,allow_dual_pmode_);
    case (CODED|PACKED|LINEAR|BPP_16):
      return convert::bitmap_to_coded_packed_linear_16bpp(bitmap_,pdat_,plut_,allow_zero_transparency_,prefer_speed_,optimize_slack_);

    default:
      throw fmt::exception("invalid combination of attributes: "
                           "coded={}, packed={}, linear={}, bpp={}",
                           (bool)celtype_.coded,
                           (bool)celtype_.packed,
                           !(bool)celtype_.lrform,
                           celtype_.bpp);
    }
}
