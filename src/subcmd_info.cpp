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

#include "byte_reader.hpp"
#include "byteswap.hpp"
#include "bytevec.hpp"
#include "ccb_flags.hpp"
#include "cel_control_chunk.hpp"
#include "chunk.hpp"
#include "chunk_reader.hpp"
#include "fmt.hpp"
#include "identify_file.hpp"
#include "image_control_chunk.hpp"
#include "options.hpp"
#include "plut.hpp"
#include "read_file.hpp"
#include "stbi.hpp"
#include "video_image.hpp"

#include <filesystem>
#include <cstdio>

namespace fs = std::filesystem;


namespace l
{
  static
  void
  print_3do_banner_info(cspan<uint8_t> data_)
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

    fmt::print("  - version: {}\n"
               "  - pattern: {:.7}\n"
               "  - size: {}\n"
               "  - height: {}\n"
               "  - width: {}\n"
               "  - depth: {}\n"
               "  - type: {}\n"
               ,
               vi.vi_Version,
               vi.vi_Pattern,
               vi.vi_Size,
               vi.vi_Height,
               vi.vi_Width,
               vi.vi_Depth,
               vi.vi_Type);
  }

  static
  void
  print_3do_cel_info(cspan<uint8_t> data_)

  {
    bool found = false;
    CelControlChunk ccc;
    ChunkVec chunks;

    ChunkReader::chunkify(data_,chunks);
    for(size_t idx = 0; idx < chunks.size(); idx++)
      {
        const auto &chunk = chunks[idx];
        switch(chunk.id())
          {
          case CHUNK_CCB:
            ccc = chunk;
            found = true;
            if(!ccc.ccbpre())
              {
                for(size_t next = (idx + 1); next < chunks.size(); next++)
                  {
                    if(chunks[next].id() == CHUNK_CCB)
                      break;
                    if(chunks[next].id() == CHUNK_PDAT)
                      {
                        const uint32_t need = (ccc.packed() ? 4u : 8u);
                        if(chunks[next].data_size() >= need)
                          {
                            ByteReader br;
                            br.reset(chunks[next].data(),need);
                            ccc.ccb_PRE0 = br.u32be();
                            if(ccc.unpacked())
                              ccc.ccb_PRE1 = br.u32be();
                          }
                        break;
                      }
                  }
              }
            fmt::print(" - id: {}\n"
                       "  - flags: 0x{:08X}\n"
                       "    - skip: {}\n"
                       "    - last: {}\n"
                       "    - npabs: {}\n"
                       "    - spabs: {}\n"
                       "    - ppabs: {}\n"
                       "    - ldsize: {}\n"
                       "    - ldprs: {}\n"
                       "    - ldppmp: {}\n"
                       "    - ldplut: {}\n"
                       "    - ccbpre: {}\n"
                       "    - yoxy: {}\n"
                       "    - acsc: {}\n"
                       "    - alsc: {}\n"
                       "    - acw: {}\n"
                       "    - accw: {}\n"
                       "    - twd: {}\n"
                       "    - lce: {}\n"
                       "    - ace: {}\n"
                       "    - maria: {}\n"
                       "    - pxor: {}\n"
                       "    - useav: {}\n"
                       "    - packed: {}\n"
                       "    - pover: 0b{:02b} ({})\n"
                       "    - plutpos: {}\n"
                       "    - bgnd: {}\n"
                       "    - noblk: {}\n"
                       "    - pluta: {}\n"
                       "  - x: 0x{:08X} ({:.2f})\n"
                       "  - y: 0x{:08X} ({:.2f})\n"
                       "  - hdx: 0x{:08X} ({:.2f})\n"
                       "  - hdy: 0x{:08X} ({:.2f})\n"
                       "  - vdx: 0x{:08X} ({:.2f})\n"
                       "  - vdy: 0x{:08X} ({:.2f})\n"
                       "  - ddx: 0x{:08X} ({:.2f})\n"
                       "  - ddy: 0x{:08X} ({:.2f})\n"
                       "  - width: {}\n"
                       "  - height: {}\n"
                       "  - ppmpc: 0x{:08X}\n"
                       "    - P0 1S: 0b{:01b} ({})\n"
                       "    - P0 MS: 0b{:02b} ({})\n"
                       "    - P0 MF: 0b{:03b} ({})\n"
                       "    - P0 DF: 0b{:02b} ({})\n"
                       "    - P0 2S: 0b{:02b} ({})\n"
                       "    - P0 AV: 0b{:05b} ({})\n"
                       "    - P0 2D: 0b{:01b} ({})\n"
                       "    - P1 1S: 0b{:01b} ({})\n"
                       "    - P1 MS: 0b{:02b} ({})\n"
                       "    - P1 MF: 0b{:03b} ({})\n"
                       "    - P1 DF: 0b{:02b} ({})\n"
                       "    - P1 2S: 0b{:02b} ({})\n"
                       "    - P1 AV: 0b{:05b} ({})\n"
                       "    - P1 2D: 0b{:01b} ({})\n"
                       "  - pre0: 0x{:08X}\n"
                       "    - literal: {}\n"
                       "    - bgnd: {}\n"
                       "    - skipx: {}\n"
                       "    - vcnt: {}\n"
                       "    - uncoded: {}\n"
                       "    - rep8: {}\n"
                       "    - bpp: {} ({}bpp)\n"
                       "  - pre1: 0x{:08X}\n"
                       "    - woffset8: {}\n"
                       "    - woffset10: {}\n"
                       "    - noswap: {}\n"
                       "    - unclsb: {}\n"
                       "    - lrform: {}\n"
                       "    - tlhpcnt: {}\n"
                       ,
                       chunk.idstr(),
                       ccc.ccb_Flags,
                       !!(ccc.ccb_Flags & CCB_SKIP),
                       !!(ccc.ccb_Flags & CCB_LAST),
                       !!(ccc.ccb_Flags & CCB_NPABS),
                       !!(ccc.ccb_Flags & CCB_SPABS),
                       !!(ccc.ccb_Flags & CCB_PPABS),
                       !!(ccc.ccb_Flags & CCB_LDSIZE),
                       !!(ccc.ccb_Flags & CCB_LDPRS),
                       !!(ccc.ccb_Flags & CCB_LDPPMP),
                       !!(ccc.ccb_Flags & CCB_LDPLUT),
                       !!(ccc.ccb_Flags & CCB_CCBPRE),
                       !!(ccc.ccb_Flags & CCB_YOXY),
                       !!(ccc.ccb_Flags & CCB_ACSC),
                       !!(ccc.ccb_Flags & CCB_ALSC),
                       !!(ccc.ccb_Flags & CCB_ACW),
                       !!(ccc.ccb_Flags & CCB_ACCW),
                       !!(ccc.ccb_Flags & CCB_TWD),
                       !!(ccc.ccb_Flags & CCB_LCE),
                       !!(ccc.ccb_Flags & CCB_ACE),
                       !!(ccc.ccb_Flags & CCB_MARIA),
                       !!(ccc.ccb_Flags & CCB_PXOR),
                       !!(ccc.ccb_Flags & CCB_USEAV),
                       !!(ccc.ccb_Flags & CCB_PACKED),
                       ccc.pover(),
                       ccc.pover_str(),
                       !!(ccc.ccb_Flags & CCB_PLUTPOS),
                       !!(ccc.ccb_Flags & CCB_BGND),
                       !!(ccc.ccb_Flags & CCB_NOBLK),
                       ((ccc.ccb_Flags & CCB_PLUTA_MASK) >> CCB_PLUTA_SHIFT),
                       static_cast<uint32_t>(ccc.ccb_X),
                       static_cast<double>(ccc.ccb_X) / 65536.0,
                       static_cast<uint32_t>(ccc.ccb_Y),
                       static_cast<double>(ccc.ccb_Y) / 65536.0,
                       static_cast<uint32_t>(ccc.ccb_hdx),
                       static_cast<double>(ccc.ccb_hdx) / 1048576.0,
                       static_cast<uint32_t>(ccc.ccb_hdy),
                       static_cast<double>(ccc.ccb_hdy) / 1048576.0,
                       static_cast<uint32_t>(ccc.ccb_vdx),
                       static_cast<double>(ccc.ccb_vdx) / 65536.0,
                       static_cast<uint32_t>(ccc.ccb_vdy),
                       static_cast<double>(ccc.ccb_vdy) / 65536.0,
                       static_cast<uint32_t>(ccc.ccb_ddx),
                       static_cast<double>(ccc.ccb_ddx) / 1048576.0,
                       static_cast<uint32_t>(ccc.ccb_ddy),
                       static_cast<double>(ccc.ccb_ddy) / 1048576.0,
                       ccc.ccb_Width,
                       ccc.ccb_Height,
                       ccc.ccb_PPMPC,
                       ccc.pixc_1s(0),
                       ccc.pixc_1s_str(0),
                       ccc.pixc_ms(0),
                       ccc.pixc_ms_str(0),
                       ccc.pixc_mf(0),
                       ccc.pixc_mf_str(0),
                       ccc.pixc_df(0),
                       ccc.pixc_df_str(0),
                       ccc.pixc_2s(0),
                       ccc.pixc_2s_str(0),
                       ccc.pixc_av(0),
                       ccc.pixc_av_str(0),
                       ccc.pixc_2d(0),
                       ccc.pixc_2d_str(0),
                       ccc.pixc_1s(1),
                       ccc.pixc_1s_str(1),
                       ccc.pixc_ms(1),
                       ccc.pixc_ms_str(1),
                       ccc.pixc_mf(1),
                       ccc.pixc_mf_str(1),
                       ccc.pixc_df(1),
                       ccc.pixc_df_str(1),
                       ccc.pixc_2s(1),
                       ccc.pixc_2s_str(1),
                       ccc.pixc_av(1),
                       ccc.pixc_av_str(1),
                       ccc.pixc_2d(1),
                       ccc.pixc_2d_str(1),
                       ccc.ccb_PRE0,
                       !!(ccc.ccb_PRE0 & PRE0_LITERAL),
                       !!(ccc.ccb_PRE0 & PRE0_BGND),
                       ((ccc.ccb_PRE0 & PRE0_SKIPX_MASK) >> PRE0_SKIPX_SHIFT),
                       ((ccc.ccb_PRE0 & PRE0_VCNT_MASK) >> PRE0_VCNT_SHIFT),
                       !!(ccc.ccb_PRE0 & PRE0_UNCODED),
                       !!(ccc.ccb_PRE0 & PRE0_REP8),
                       ((ccc.ccb_PRE0 & PRE0_BPP_MASK) >> PRE0_BPP_SHIFT),
                       ccc.bpp(),
                       ccc.ccb_PRE1,
                       ((ccc.ccb_PRE1 & PRE1_WOFFSET8_MASK) >> PRE1_WOFFSET8_SHIFT),
                       ((ccc.ccb_PRE1 & PRE1_WOFFSET10_MASK) >> PRE1_WOFFSET10_SHIFT),
                       !!(ccc.ccb_PRE1 & PRE1_NOSWAP),
                       ((ccc.ccb_PRE1 & PRE1_TLLSB_MASK) >> PRE1_TLLSB_SHIFT),
                       !!(ccc.ccb_PRE1 & PRE1_LRFORM),
                       ((ccc.ccb_PRE1 & PRE1_TLHPCNT_MASK) >> PRE1_TLHPCNT_SHIFT)
                       );
            break;
          case CHUNK_PLUT:
            PLUT plut;

            plut = chunk;
            found = true;

            fmt::print(" - id: {}\n"
                       "  - plut:\n",
                       chunk.idstr());
            for(std::size_t i = 0; i < plut.size(); i++)
              {
                fmt::print("   - {:02x}: {:04x}\n",
                           i,
                           plut[i]);
              }
            break;
          }
      }

    if(!found)
      throw fmt::exception("unable to find valid CEL chunks");
  }

  static
  void
  print_3do_image_info(cspan<uint8_t> data_)
  {
    bool found = false;
    ChunkVec chunks;

    ChunkReader::chunkify(data_,chunks);
    for(const auto &chunk : chunks)
      {
        if(chunk.id() != CHUNK_IMAG)
          continue;

        ImageControlChunk icc;
        icc = chunk;
        found = true;

        fmt::print("  - id: {}\n"
                   "  - w: {}\n"
                   "  - h: {}\n"
                   "  - bytesperrow: {}\n"
                   "  - bitsperpixel: {}\n"
                   "  - numcomponents: {}\n"
                   "  - numplanes: {} ({})\n"
                   "  - colorspace: {} ({})\n"
                   "  - comptype: {} ({})\n"
                   "  - hvformat: {} ({})\n"
                   "  - pixelorder: {} ({})\n"
                   "  - version: {}\n"
                   ,
                   icc.id.str(),
                   icc.w,
                   icc.h,
                   icc.bytesperrow,
                   icc.bitsperpixel,
                   icc.numcomponents,
                   icc.numplanes,
                   icc.numplanes_str(),
                   icc.colorspace,
                   icc.colorspace_str(),
                   icc.comptype,
                   icc.comptype_str(),
                   icc.hvformat,
                   icc.hvformat_str(),
                   icc.pixelorder,
                   icc.pixelorder_str(),
                   icc.version);
      }

    if(!found)
      throw std::runtime_error("no IMAG control chunk found");
  }

  static
  void
  print_3do_lrform_info(cspan<uint8_t> data_)
  {
    const int w = ((data_.size() == (320 * 240 * 2)) ? 320 : 352);
    const int h = ((data_.size() == (320 * 240 * 2)) ? 240 : 288);
    fmt::print("  - type: raw LRFORM\n"
               "  - w: {}\n"
               "  - h: {}\n"
               "  - bpp: 16\n"
               "  - size: {}\n",
               w,h,data_.size());
  }

  static
  void
  print_nfs_shpm_info(cspan<uint8_t> data_)
  {
    ByteReader br;
    if(data_.size() < 16)
      throw fmt::exception("NFS SHPM file is truncated: {} bytes",data_.size());

    br.reset(data_);
    br.skip(4);
    const uint32_t file_len  = br.u32be();
    const uint32_t obj_count = br.u32be();
    br.skip(4);

    if(obj_count > ((data_.size() - 16) / 8))
      throw fmt::exception("NFS SHPM object count {} exceeds file size {}",
                           obj_count,data_.size());

    fmt::print("  - type: NFS SHPM\n"
               "  - length: {}\n"
               "  - objects: {}\n",
               file_len,obj_count);

    for(uint32_t i = 0; i < obj_count; i++)
      {
        char obj_id[5] = {};
        br.read(obj_id,4);
        const uint32_t off = br.u32be();
        if((off > data_.size()) || ((data_.size() - off) < 16))
          throw fmt::exception("NFS SHPM object offset {} exceeds file size {}",
                               off,data_.size());

        ByteReader obr;
        obr.reset(data_);
        obr.seek(off);
        const uint8_t otype = obr.u8();
        const int32_t plut_off = obr.i24be();
        const uint16_t ow = obr.u16be();
        const uint16_t oh = obr.u16be();
        if(!(otype & 0x10))
          {
            const int64_t plut_pos = (static_cast<int64_t>(off) + 16 + plut_off);
            if((plut_pos < 0) ||
               (static_cast<size_t>(plut_pos) > data_.size()) ||
               ((data_.size() - static_cast<size_t>(plut_pos)) < 64))
              throw fmt::exception("NFS SHPM PLUT offset {} out of bounds",plut_pos);
          }
        fmt::print("   - id: '{}'; offset: {}; type: 0x{:02X}; w: {}; h: {}\n",
                   obj_id,off,otype,ow,oh);
      }
  }

  static void print_data_info(cspan<uint8_t> data_);

  static
  void
  print_nfs_wwww_info(cspan<uint8_t> data_)
  {
    ByteReader br;
    if(data_.size() < 8)
      throw fmt::exception("NFS wwww file is truncated: {} bytes",data_.size());

    br.reset(data_);
    br.skip(4);
    const uint32_t count = br.u32be();
    if(count > ((data_.size() - 8) / 4))
      throw fmt::exception("NFS wwww entry count {} exceeds file size {}",
                           count,data_.size());

    std::vector<uint32_t> offsets(count);
    for(uint32_t i = 0; i < count; i++)
      offsets[i] = br.u32be();

    fmt::print("  - type: NFS wwww\n"
               "  - entries: {}\n",
               count);

    for(uint32_t i = 0; i < count; i++)
      {
        const size_t start = offsets[i];
        if(start == 0)
          continue;
        uint32_t next_idx = (i + 1);
        while((next_idx < count) && (offsets[next_idx] == 0))
          next_idx++;
        const size_t end = ((next_idx < count) ? static_cast<size_t>(offsets[next_idx]) : data_.size());
        if((start > data_.size()) || (end > data_.size()) || (end < start))
          throw fmt::exception("NFS wwww entry {} range [{}, {}) out of bounds",
                               i,start,end);

        fmt::print(" - entry {} [{}, {}):\n",i,start,end);
        l::print_data_info(data_(start,end));
      }
  }

  static
  void
  print_stbi_info(const uint32_t type_,
                  cspan<uint8_t> data_)
  {
    int w = 0, h = 0, comp = 0;
    if(!stbi_info(data_,w,h,comp))
      throw std::runtime_error("failed to read image header");

    fmt::print("  - format: {}\n"
               "  - w: {}\n"
               "  - h: {}\n"
               "  - channels: {}\n",
               Chunk::idstr(type_),w,h,comp);
  }

  static
  void
  print_data_info(cspan<uint8_t> data_)
  {
    const uint32_t type = IdentifyFile::identify(data_);
    switch(type)
      {
      case FILE_ID_3DO_CEL:
      case FILE_ID_3DO_ANIM:
        l::print_3do_cel_info(data_);
        break;
      case FILE_ID_3DO_IMAGE:
        l::print_3do_image_info(data_);
        break;
      case FILE_ID_3DO_BANNER:
        l::print_3do_banner_info(data_);
        break;
      case FILE_ID_3DO_LRFORM:
        l::print_3do_lrform_info(data_);
        break;
      case FILE_ID_NFS_SHPM:
        l::print_nfs_shpm_info(data_);
        break;
      case FILE_ID_NFS_WWWW:
        l::print_nfs_wwww_info(data_);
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
        l::print_stbi_info(type,data_);
        break;
      default:
        throw std::runtime_error("unknown file type");
      }
  }

  static
  bool
  info(const fs::path &filepath_)
  {
    ByteVec data;

    fmt::print("{}:\n",filepath_);

    try
      {
        ReadFile::read(filepath_,data);
        l::print_data_info(data);
        return true;
      }
    catch(const std::system_error &e_)
      {
        fmt::print(" - ERROR - {} ({})\n",e_.what(),e_.code().message());
      }
    catch(const std::exception &e_)
      {
        fmt::print(" - ERROR - {}\n",e_.what());
      }

    return false;
  }
}

namespace SubCmd
{
  void
  info(const Options::Info &opts_)
  {
    bool success = true;

    for(const auto &filepath : opts_.filepaths)
      {
        if(!l::info(filepath))
          success = false;
      }

    if(!success)
      throw fmt::exception("failed to inspect one or more files");
  }
}
