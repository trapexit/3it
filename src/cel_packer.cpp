/*
  ISC License

  Copyright (c) 2025, Antonio SJ Musumeci <trapexit@spawn.link>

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

// Docs:
// https://3dodev.com/documentation/development/opera/pf25/ppgfldr/ggsfldr/gpgfldr/5gpgd
// https://3dodev.com/documentation/development/opera/pf25/ppgfldr/ggsfldr/gpgfldr/3gpga

/*
  This code is intentionally straightforward rather than micro-optimized,
  but the hot path still avoids avoidable work:

  0. Initialize the abstract packed image metadata.
  1. Convert each bitmap row to packed-source pixels and run dynamic
  programming over that row to find the minimum-cost legal encoding.
  2. Encode the abstract packets as 3DO packed row bitstreams.
  3. Pad each row bitstream to at least 2 words and then to a 32-bit
  boundary.
  4. Serialize the row bitstreams into a byte vector for writing to
  disk.
*/

#include "cel_packer.hpp"

#include "bitmap.hpp"
#include "bits_and_bytes.hpp"
#include "bitstream.hpp"
#include "bpp.hpp"
#include "byte_reader.hpp"
#include "bytevec.hpp"
#include "ccb_flags.hpp"
#include "packed.hpp"
#include "pixel_converter.hpp"

#include "fmt.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <vector>

typedef std::vector<BitStream> BitStreamVec;

static constexpr u32 MAX_PACKET_PIXELS = (1u << DATA_PACKET_PIXEL_COUNT_SIZE);

struct PackedDataPacket
{
  uint8_t type;
  uint8_t bpp = 0;
  u32 count = 0;
  u32 pixel = 0;
  std::vector<u32> pixels;

  bool is_literal() const { return type == PACK_LITERAL; };
  bool is_packed() const { return type == PACK_PACKED; };
  bool is_transparent() const { return type == PACK_TRANSPARENT; };
  bool is_eol() const { return type == PACK_EOL; };

  u32 pixel_count() const;
  u32 size_in_bits() const;
};

struct PackedDataPacketVec : public std::vector<PackedDataPacket>
{
  u32 pixel_count() const;
  u32 size_in_bits() const;
};

struct AbstractPackedImage : public std::vector<PackedDataPacketVec>
{
  u32 bpp;
  u32 line_width;
  u32 offset_width;
  u32 size_in_bits() const;
};

struct RowChoice
{
  size_t begin;
  size_t end;
  u32 type;
};


u32
PackedDataPacket::pixel_count() const
{
  if(is_literal())
    return pixels.size();

  return count;
}

u32
PackedDataPacketVec::pixel_count() const
{
  u32 c;

  c = 0;
  for(const auto &pdp : *this)
    {
      c += pdp.pixel_count();
    }

  return c;
}

u32
PackedDataPacketVec::size_in_bits() const
{
  u32 c;

  c = 0;
  for(const auto &pdp : *this)
    {
      c += pdp.size_in_bits();
    }

  return c;
}

u32
PackedDataPacket::size_in_bits() const
{
  const u32 n_pixels = pixel_count();

  switch(type)
    {
    case PACK_LITERAL:
      return (DATA_PACKET_DATA_TYPE_SIZE +
              DATA_PACKET_PIXEL_COUNT_SIZE +
              (n_pixels * bpp));
    case PACK_TRANSPARENT:
      return (DATA_PACKET_DATA_TYPE_SIZE +
              DATA_PACKET_PIXEL_COUNT_SIZE);
    case PACK_PACKED:
      return (DATA_PACKET_DATA_TYPE_SIZE +
              DATA_PACKET_PIXEL_COUNT_SIZE +
              bpp);
    case PACK_EOL:
      return (DATA_PACKET_DATA_TYPE_SIZE);
    }

  return 0;
}

u32
AbstractPackedImage::size_in_bits() const
{
  u32 c;

  c = 0;
  for(const auto &pdpvec : *this)
    {
      c += pdpvec.size_in_bits();
    }

  return c;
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

  throw std::runtime_error("invalid bpp");
}

#define ALPHA 0xFFFFFFFF

static
void
pass0_init_api(const Bitmap            &b_,
               const RGBA8888Converter &pc_,
               AbstractPackedImage     &api_)
{
  api_.bpp = pc_.bpp();
  api_.line_width = b_.w;
  api_.offset_width = ::calc_offset_width(pc_.bpp());
  api_.resize(b_.h);
}

static
std::vector<u32>
build_row_pixels(const Bitmap            &b_,
                 const RGBA8888Converter &pc_,
                 const size_t             row_)
{
  std::vector<u32> pixels;

  pixels.reserve(b_.w);
  for(size_t x = 0; x < b_.w; x++)
    {
      RGBA8888 p;

      // If alpha is 0 then zero out the color to make packing easier later.
      p = *b_.xy(x,row_);
      if(p.a == 0)
        pixels.emplace_back(ALPHA);
      else
        pixels.emplace_back(pc_.convert(&p));
    }

  return pixels;
}

static
PackedDataPacket
build_packet_from_range(const std::vector<u32> &pixels_,
                        const u32               bpp_,
                        const size_t            begin_,
                        const size_t            end_,
                        const u32               type_,
                        const bool              zero_transparency_)
{
  PackedDataPacket pdp;
  const size_t len = (end_ - begin_);

  pdp.bpp = bpp_;
  pdp.count = len;
  pdp.type = type_;
  if(len == 0)
    return pdp;

  if(type_ == PACK_TRANSPARENT)
    return pdp;

  if(type_ == PACK_PACKED)
    {
      if(pixels_[begin_] == ALPHA)
        throw std::runtime_error("cel_packer: transparent packed pixel");

      pdp.pixel = pixels_[begin_];
      return pdp;
    }

  if(type_ != PACK_LITERAL)
    throw std::runtime_error("cel_packer: invalid packet type");

  pdp.pixels.reserve(len);
  for(size_t i = begin_; i < end_; ++i)
    {
      if(pixels_[i] != ALPHA)
        pdp.pixels.emplace_back(pixels_[i]);
      else if(zero_transparency_)
        pdp.pixels.emplace_back(0);
      else
        throw std::runtime_error("cel_packer: ALPHA sentinel found in literal range");
    }

  return pdp;
}

static
u32
packet_size_in_bits(const u32 type_,
                    const u32 count_,
                    const u32 bpp_)
{
  switch(type_)
    {
    case PACK_LITERAL:
      return (DATA_PACKET_DATA_TYPE_SIZE +
              DATA_PACKET_PIXEL_COUNT_SIZE +
              (count_ * bpp_));
    case PACK_TRANSPARENT:
      return (DATA_PACKET_DATA_TYPE_SIZE +
              DATA_PACKET_PIXEL_COUNT_SIZE);
    case PACK_PACKED:
      return (DATA_PACKET_DATA_TYPE_SIZE +
              DATA_PACKET_PIXEL_COUNT_SIZE +
              bpp_);
    case PACK_EOL:
      return DATA_PACKET_DATA_TYPE_SIZE;
    }

  return 0;
}

static
bool
pass1_choice_is_better(const RowChoice &candidate_,
                       const RowChoice &current_,
                       const u32        candidate_packets_,
                       const u32        current_packets_)
{
  const auto candidate_count = candidate_.end - candidate_.begin;
  const auto current_count = current_.end - current_.begin;

  if(candidate_packets_ != current_packets_)
    return candidate_packets_ < current_packets_;
  if(candidate_count != current_count)
    return candidate_count > current_count;
  return candidate_.type > current_.type;
}

static
PackedDataPacketVec
pass1b_optimize_row_for_speed(const std::vector<u32> &pixels_,
                              const u32               bpp_,
                              const bool              zero_transparency_,
                              const std::vector<bool> &transparent_suffix_,
                              const std::vector<u32> &best_cost_,
                              const u32               slack_)
{
  const size_t n = pixels_.size();
  const size_t stride = (slack_ + 1);
  const u32 INF = std::numeric_limits<u32>::max();
  std::vector<u32> alpha_prefix(n + 1,0);
  std::vector<u32> dp_lz((n + 1) * stride,INF);
  std::vector<u32> dp_pk((n + 1) * stride,INF);
  std::vector<RowChoice> dp_choice((n + 1) * stride);
  std::vector<u32> dp_next_s((n + 1) * stride,0);

  for(size_t i = 0; i < n; ++i)
    alpha_prefix[i + 1] = alpha_prefix[i] + ((pixels_[i] == ALPHA) ? 1u : 0u);

  for(u32 s = 0; s <= slack_; ++s)
    {
      dp_lz[n * stride + s] = 0;
      dp_pk[n * stride + s] = 1;
    }

  for(size_t pos = n; pos-- > 0;)
    {
      const size_t row_off = (pos * stride);
      const u32 base_cost = best_cost_[pos];

      auto consider = [&](const size_t end_,
                          const u32    type_)
      {
        const u32 total_cost =
          ((type_ == PACK_EOL) ?
           DATA_PACKET_DATA_TYPE_SIZE :
           (packet_size_in_bits(type_,end_ - pos,bpp_) + best_cost_[end_]));
        const u32 rc = (total_cost - base_cost);

        if(rc > slack_)
          return;

        if(type_ == PACK_EOL)
          {
            for(u32 s = rc; s <= slack_; ++s)
              {
                const size_t idx = (row_off + s);
                if((0 < dp_lz[idx]) ||
                   ((0 == dp_lz[idx]) && (1 < dp_pk[idx])))
                  {
                    dp_lz[idx] = 0;
                    dp_pk[idx] = 1;
                    dp_choice[idx] = {pos,end_,type_};
                    dp_next_s[idx] = 0;
                  }
              }
            return;
          }

        const u32 add_lz =
          (((type_ == PACK_LITERAL) && zero_transparency_) ?
           (alpha_prefix[end_] - alpha_prefix[pos]) :
           0u);
        const size_t end_off = (end_ * stride);

        for(u32 s = rc; s <= slack_; ++s)
          {
            const u32 next_s = (s - rc);
            const size_t nidx = (end_off + next_s);
            if(dp_pk[nidx] == INF)
              continue;

            const u32 cand_lz = (add_lz + dp_lz[nidx]);
            const u32 cand_pk = (1u + dp_pk[nidx]);
            const size_t idx = (row_off + s);

            const size_t cur_len = (dp_choice[idx].end - dp_choice[idx].begin);
            const size_t cand_len = (end_ - pos);

            if((cand_lz < dp_lz[idx]) ||
               ((cand_lz == dp_lz[idx]) && (cand_pk < dp_pk[idx])) ||
               ((cand_lz == dp_lz[idx]) && (cand_pk == dp_pk[idx]) &&
                ((cand_len > cur_len) ||
                 ((cand_len == cur_len) && (type_ > dp_choice[idx].type)))))
              {
                dp_lz[idx] = cand_lz;
                dp_pk[idx] = cand_pk;
                dp_choice[idx] = {pos,end_,type_};
                dp_next_s[idx] = next_s;
              }
          }
      };

      if(transparent_suffix_[pos])
        consider(n,PACK_EOL);

      if(zero_transparency_)
        {
          for(size_t end = pos + 1;
              (end <= n) && ((end - pos) <= MAX_PACKET_PIXELS);
              ++end)
            consider(end,PACK_LITERAL);
        }

      if(pixels_[pos] == ALPHA)
        {
          size_t end = pos;

          while((end < n) &&
                ((end - pos) < MAX_PACKET_PIXELS) &&
                (pixels_[end] == ALPHA))
            {
              ++end;
              if(transparent_suffix_[end])
                continue;

              consider(end,PACK_TRANSPARENT);
            }
        }
      else
        {
          size_t packed_end = pos + 1;

          while((packed_end < n) &&
                ((packed_end - pos) < MAX_PACKET_PIXELS) &&
                (pixels_[packed_end] == pixels_[pos]) &&
                (pixels_[packed_end] != ALPHA))
            ++packed_end;

          if(!zero_transparency_)
            {
              for(size_t end = pos + 1;
                  (end <= n) && ((end - pos) <= MAX_PACKET_PIXELS) && (pixels_[end - 1] != ALPHA);
                  ++end)
                consider(end,PACK_LITERAL);
            }

          for(size_t end = pos + 2; end <= packed_end; ++end)
            consider(end,PACK_PACKED);
        }
    }

  PackedDataPacketVec out;
  size_t pos = 0;
  u32 s = slack_;
  while(pos < n)
    {
      const size_t idx = (pos * stride + s);
      const RowChoice &choice = dp_choice[idx];
      PackedDataPacket packet;

      if(choice.type == PACK_EOL)
        {
          packet.type = PACK_EOL;
          packet.bpp = bpp_;
          out.emplace_back(std::move(packet));
          break;
        }

      packet = build_packet_from_range(pixels_,
                                       bpp_,
                                       choice.begin,
                                       choice.end,
                                       choice.type,
                                       zero_transparency_);
      out.emplace_back(std::move(packet));
      pos = choice.end;
      s = dp_next_s[idx];
    }

  if(out.empty() || !out.back().is_eol())
    {
      PackedDataPacket eol;
      eol.type = PACK_EOL;
      eol.bpp = bpp_;
      out.emplace_back(std::move(eol));
    }

  return out;
}

static
u32
calc_min_packets_no_lit_zeros(const std::vector<u32> &pixels_)
{
  size_t last_opaque = pixels_.size();

  while((last_opaque > 0) && (pixels_[last_opaque - 1] == ALPHA))
    --last_opaque;

  u32 packets = 1u; // PACK_EOL
  size_t pos = 0;

  while(pos < last_opaque)
    {
      const bool is_alpha = (pixels_[pos] == ALPHA);
      size_t end = pos + 1;

      while((end < last_opaque) && ((pixels_[end] == ALPHA) == is_alpha))
        ++end;

      const size_t run_len = (end - pos);
      packets += static_cast<u32>((run_len + MAX_PACKET_PIXELS - 1u) / MAX_PACKET_PIXELS);
      pos = end;
    }

  return packets;
}

static
PackedDataPacketVec
pass1_optimize_row_encoding(const std::vector<u32> &pixels_,
                            const u32               bpp_,
                            const u32               offset_width_,
                            const bool              zero_transparency_,
                            const bool              optimize_slack_,
                            const bool              is_last_row_)
{
  const size_t n = pixels_.size();
  std::vector<u32> best_cost(n + 1,std::numeric_limits<u32>::max());
  std::vector<u32> best_packets(n + 1,std::numeric_limits<u32>::max());
  std::vector<RowChoice> best_choice(n + 1);
  std::vector<bool> has_choice(n + 1,false);
  std::vector<bool> transparent_suffix(n + 1,false);

  transparent_suffix[n] = true;
  for(size_t pos = n; pos-- > 0;)
    transparent_suffix[pos] = (pixels_[pos] == ALPHA) && transparent_suffix[pos + 1];

  // Include the mandatory 2-bit PACK_EOL terminator in every row's cost.
  best_cost[n] = DATA_PACKET_DATA_TYPE_SIZE;
  best_packets[n] = 1;
  has_choice[n] = true;
  for(size_t pos = n; pos-- > 0;)
    {
      auto consider_choice = [&](const size_t end_,
                                 const u32    type_)
      {
        u32 total_cost;
        u32 total_packets;

        if(type_ == PACK_EOL)
          {
            total_cost = DATA_PACKET_DATA_TYPE_SIZE;
            total_packets = 1;
          }
        else
          {
            const u32 packet_cost = packet_size_in_bits(type_,
                                                        end_ - pos,
                                                        bpp_);
            total_cost = packet_cost + best_cost[end_];
            total_packets = 1 + best_packets[end_];
          }

        const RowChoice choice = {pos,end_,type_};

        if(!has_choice[pos] ||
           (total_cost < best_cost[pos]) ||
           ((total_cost == best_cost[pos]) &&
            pass1_choice_is_better(choice,
                                   best_choice[pos],
                                   total_packets,
                                   best_packets[pos])))
          {
            best_cost[pos] = total_cost;
            best_packets[pos] = total_packets;
            best_choice[pos] = choice;
            has_choice[pos] = true;
          }
      };

      if(transparent_suffix[pos])
        consider_choice(n,PACK_EOL);

      if(zero_transparency_)
        {
          for(size_t end = pos + 1;
              (end <= n) && ((end - pos) <= MAX_PACKET_PIXELS);
              ++end)
            {
              consider_choice(end,PACK_LITERAL);
            }
        }

      if(pixels_[pos] == ALPHA)
        {
          size_t end = pos;

          while((end < n) &&
                ((end - pos) < MAX_PACKET_PIXELS) &&
                (pixels_[end] == ALPHA))
            {
              ++end;
              if(transparent_suffix[end])
                continue;

              consider_choice(end,PACK_TRANSPARENT);
            }
        }
      else
        {
          size_t packed_end = pos + 1;

          while((packed_end < n) &&
                ((packed_end - pos) < MAX_PACKET_PIXELS) &&
                (pixels_[packed_end] == pixels_[pos]) &&
                (pixels_[packed_end] != ALPHA))
            ++packed_end;

          if(!zero_transparency_)
            {
              for(size_t end = pos + 1;
                  (end <= n) && ((end - pos) <= MAX_PACKET_PIXELS) && (pixels_[end - 1] != ALPHA);
                  ++end)
                {
                  consider_choice(end,PACK_LITERAL);
                }
            }

          for(size_t end = pos + 2; end <= packed_end; ++end)
            {
              consider_choice(end,PACK_PACKED);
            }
        }
    }

  if(!has_choice[0])
    throw std::runtime_error("cel_packer: row candidate enumeration failed");

  // Spend free padding slack (when NOT an EOL-spill candidate) to replace
  // literal-zero transparent pixels with DUP PACK_TRANSPARENT / PACK_EOL
  // and minimize total packet count at zero byte cost.
  if(optimize_slack_)
    {
      const u32 b_with_eol = (offset_width_ + best_cost[0]);
      const u32 b_no_eol = (b_with_eol - DATA_PACKET_DATA_TYPE_SIZE);
      const u32 w_no = std::max<u32>(2u,(b_no_eol + 31u) / 32u);
      const u32 w_yes = std::max<u32>(2u,(b_with_eol + 31u) / 32u);
      const bool eol_spill_candidate = (!is_last_row_ && (w_yes > w_no));

      if(!eol_spill_candidate)
        {
          const u32 slack = std::min<u32>(64u,(w_yes * 32u) - b_with_eol);

          if(slack > 0)
            {
              bool has_lit_zeros = false;

              if(zero_transparency_)
                {
                  for(size_t pos = 0; (pos < n) && !has_lit_zeros;)
                    {
                      const RowChoice &choice = best_choice[pos];
                      if(choice.type == PACK_EOL)
                        break;
                      if(choice.type == PACK_LITERAL)
                        {
                          for(size_t i = choice.begin; i < choice.end; ++i)
                            {
                              if(pixels_[i] == ALPHA)
                                {
                                  has_lit_zeros = true;
                                  break;
                                }
                            }
                        }
                      pos = choice.end;
                    }
                }

              if(has_lit_zeros ||
                 (best_packets[0] > ::calc_min_packets_no_lit_zeros(pixels_)))
                return pass1b_optimize_row_for_speed(pixels_,
                                                     bpp_,
                                                     zero_transparency_,
                                                     transparent_suffix,
                                                     best_cost,
                                                     slack);
            }
        }
    }

  PackedDataPacketVec out;
  for(size_t pos = 0; pos < n;)
    {
      const RowChoice &choice = best_choice[pos];
      PackedDataPacket packet;

      if(choice.type == PACK_EOL)
        {
          packet.type = PACK_EOL;
          packet.bpp = bpp_;
          out.emplace_back(std::move(packet));
          break;
        }

      packet = build_packet_from_range(pixels_,
                                       bpp_,
                                       choice.begin,
                                       choice.end,
                                       choice.type,
                                       zero_transparency_);
      out.emplace_back(std::move(packet));
      pos = choice.end;
    }

  if(out.empty() || !out.back().is_eol())
    {
      PackedDataPacket eol;
      eol.type = PACK_EOL;
      eol.bpp = bpp_;
      out.emplace_back(std::move(eol));
    }

  return out;
}

static
void
pass1_optimize_rows(const Bitmap            &b_,
                    const RGBA8888Converter &pc_,
                    AbstractPackedImage     &api_,
                    const bool               zero_transparency_,
                    const bool               optimize_slack_)
{
  for(size_t row = 0; row < api_.size(); row++)
    {
      const auto pixels = build_row_pixels(b_,pc_,row);
      const bool is_last_row = ((row + 1) == api_.size());
      api_[row] = pass1_optimize_row_encoding(pixels,
                                              api_.bpp,
                                              api_.offset_width,
                                              zero_transparency_,
                                              optimize_slack_,
                                              is_last_row);
    }
}

static
void
pass2_api_to_bitstreams(const AbstractPackedImage &api_,
                        BitStreamVec              &rows_,
                        std::vector<u64>          &bits_before_eol_)
{
  rows_.clear();
  rows_.resize(api_.size());
  bits_before_eol_.assign(api_.size(),0);
  for(size_t i = 0; i < api_.size(); i++)
    {
      const auto &pdpvec = api_[i];
      auto       &row    = rows_[i];
      bool        wrote_eol = false;

      // Reserve space for the row offset header.
      row.write(api_.offset_width,0);
      for(const auto &pdp : pdpvec)
        {
          const u32 count = pdp.pixel_count();

          if(pdp.type == PACK_EOL)
            {
              bits_before_eol_[i] = row.tell_bits();
              wrote_eol = true;
            }

          row.write(DATA_PACKET_DATA_TYPE_SIZE,pdp.type);
          switch(pdp.type)
            {
            case PACK_PACKED:
              row.write(DATA_PACKET_PIXEL_COUNT_SIZE,
                        count-1);
              row.write(api_.bpp,
                        pdp.pixel);
              break;
            case PACK_LITERAL:
              row.write(DATA_PACKET_PIXEL_COUNT_SIZE,
                        count-1);
              for(const auto pixel : pdp.pixels)
                row.write(api_.bpp,pixel);
              break;
            case PACK_TRANSPARENT:
              row.write(DATA_PACKET_PIXEL_COUNT_SIZE,
                        count-1);
              break;
            case PACK_EOL:
              break;
            }
        }

      if(!wrote_eol)
        {
          bits_before_eol_[i] = row.tell_bits();
          row.write(DATA_PACKET_DATA_TYPE_SIZE,PACK_EOL);
        }

      // Finalize the row offset header before padding.
      {
        const u64 word_offset = std::max<u64>(2,
                                              row.tell_32bits_round_up());
        const u64 max_offset = ((api_.offset_width == 8) ? 0xFFu : 0x3FFu);
        const u64 encoded_offset = (word_offset - 2);

        if(encoded_offset > max_offset)
          throw std::runtime_error("cel_packer: packed row exceeds maximum 3DO word offset");

        row.write(0,
                  api_.offset_width,
                  encoded_offset);
      }
    }
}

static
void
pad_row(BitStream &row_)
{
  if(row_.tell_bits() < (2 * BITS_PER_WORD))
    row_.zero_till_64bit_boundary();
  else
    row_.zero_till_32bit_boundary();
}

static
void
pass3_trim_eol_spill_and_pad_rows(const AbstractPackedImage &api_,
                                  BitStreamVec              &rows_,
                                  const std::vector<u64>    &bits_before_eol_)
{
  if(rows_.empty())
    return;

  // Always keep explicit PACK_EOL on the final row (emulator + memory safety).
  pad_row(rows_.back());

  // Walk bottom-to-top so row[i+1]'s offset header is finalized before checking.
  // Safe EOL-spill elimination: only trim the 2-bit PACK_EOL spill word when
  // row[i+1] starts with 00 (rem==0) or 0 (rem==1), verified on Sanyo TRY.
  for(size_t i = rows_.size() - 1; i-- > 0;)
    {
      BitStream &row = rows_[i];
      BitStream &next = rows_[i + 1];
      const u64 b_no = bits_before_eol_[i];
      const u64 b_yes = row.tell_bits();
      const u64 w_no = std::max<u64>(2,(b_no + 31u) / 32u);
      const u64 w_yes = std::max<u64>(2,(b_yes + 31u) / 32u);

      if(w_yes > w_no)
        {
          const u64 rem = ((w_no * BITS_PER_WORD) - b_no);
          const bool next_ok =
            (((rem == 0) && (next.read_bit(0) == 0) && (next.read_bit(1) == 0)) ||
             ((rem == 1) && (next.read_bit(0) == 0)));

          if(next_ok)
            {
              row.rewind(b_yes - b_no);
              pad_row(row);
              row.shrink_to_idx();
              row.write(0,
                        api_.offset_width,
                        (w_no - 2));
              continue;
            }
        }

      pad_row(row);
    }
}

static
void
pass4_bitstreams_to_bytevec(const BitStreamVec &rows_,
                            ByteVec            &pdat_)
{
  pdat_.clear();
  for(const auto &row : rows_)
    {
      if(row.tell_bits() < (2 * BITS_PER_WORD))
        throw std::runtime_error("cel_packer: row is shorter than 2 words after padding");
      if(row.tell_bits() & 31)
        throw std::runtime_error("cel_packer: row is not word-aligned after padding");
      pdat_.insert(pdat_.end(),
                   row.begin(),
                   row.idx_end());
    }
}

static
void
pack_with_mode(const Bitmap            &b_,
               const RGBA8888Converter &pc_,
               const bool               zero_transparency_,
               const bool               optimize_slack_,
               ByteVec                 &pdat_)
{
  AbstractPackedImage api;
  BitStreamVec rows;
  std::vector<u64> bits_before_eol;

  pass0_init_api(b_,pc_,api);
  pass1_optimize_rows(b_,pc_,api,zero_transparency_,optimize_slack_);
  pass2_api_to_bitstreams(api,rows,bits_before_eol);
  pass3_trim_eol_spill_and_pad_rows(api,rows,bits_before_eol);
  pass4_bitstreams_to_bytevec(rows,pdat_);
}

static
bool
can_use_zero_transparency(const Bitmap            &b_,
                          const RGBA8888Converter &pc_)
{
  bool has_transparency = false;

  for(size_t y = 0; y < b_.h; ++y)
    {
      for(size_t x = 0; x < b_.w; ++x)
        {
          const RGBA8888 *pixel = b_.xy(x,y);

          if(pixel->a == 0)
            has_transparency = true;
          else if(pc_.convert(pixel) == 0)
            return false;
        }
    }

  return has_transparency;
}

bool
CelPacker::pack_zero_transparency(const Bitmap            &b_,
                                  const RGBA8888Converter &pc_,
                                  ByteVec                 &pdat_,
                                  const bool               optimize_slack_)
{
  if((pc_.bpp() >= BPP_16) || !::can_use_zero_transparency(b_,pc_))
    return false;

  ::pack_with_mode(b_,pc_,true,optimize_slack_,pdat_);
  return true;
}

static
u32
read_pdat_bits(const ByteVec &pdat_,
               const size_t   bit_pos_,
               const u32      nbits_)
{
  u32 val = 0;

  for(u32 i = 0; i < nbits_; ++i)
    {
      const size_t p = (bit_pos_ + i);
      val = ((val << 1) | ((pdat_[p >> 3] >> (7 - (p & 7))) & 1u));
    }

  return val;
}

uint64_t
CelPacker::estimate_madam_cost(const ByteVec &pdat_,
                               const uint32_t bpp_,
                               const uint32_t h_,
                               const bool     zero_transparency_)
{
  if(pdat_.empty())
    return std::numeric_limits<uint64_t>::max();

  const u32 off_w = ((bpp_ <= 6) ? 8u : 16u);
  const size_t total_bits = (pdat_.size() * 8u);
  size_t byte_off = 0;
  uint64_t packets = 0;
  uint64_t lit_zeros = 0;

  for(uint32_t r = 0; r < h_; ++r)
    {
      if((byte_off * 8u + off_w) > total_bits)
        break;
      const u32 row_words = (::read_pdat_bits(pdat_,byte_off * 8u,off_w) + 2u);
      const size_t next_off = (byte_off + (static_cast<size_t>(row_words) * 4u));
      const size_t row_end_bits = std::min(total_bits,next_off * 8u);
      size_t bp = (byte_off * 8u + off_w);

      while((bp + 2u) <= row_end_bits)
        {
          const u32 type = ::read_pdat_bits(pdat_,bp,2u);
          bp += 2u;
          ++packets;

          if(type == PACK_EOL)
            break;

          if((bp + 6u) > row_end_bits)
            break;
          const u32 count = (::read_pdat_bits(pdat_,bp,6u) + 1u);
          bp += 6u;

          if(type == PACK_LITERAL)
            {
              for(u32 k = 0; (k < count) && ((bp + bpp_) <= row_end_bits); ++k)
                {
                  const u32 px = ::read_pdat_bits(pdat_,bp,bpp_);
                  bp += bpp_;
                  if(zero_transparency_ && (px == 0))
                    ++lit_zeros;
                }
            }
          else if(type == PACK_PACKED)
            {
              if((bp + bpp_) > row_end_bits)
                break;
              const u32 px = ::read_pdat_bits(pdat_,bp,bpp_);
              bp += bpp_;
              if(zero_transparency_ && (px == 0))
                lit_zeros += count;
            }
        }

      byte_off = next_off;
    }

  // Calibrated to Sanyo TRY hardware benchmarks (B2/B3/B4):
  // ~125 ns/word DRAM fetch + ~27 ns/packet decode + ~22 ns/pixel BGND=0 vs PACK_TRANSPARENT.
  const uint64_t words = (pdat_.size() / 4u);
  return ((words * 125ULL) + (packets * 27ULL) + (lit_zeros * 22ULL));
}

bool
CelPacker::pack(const Bitmap            &b_,
                const RGBA8888Converter &pc_,
                ByteVec                 &pdat_,
                const bool               allow_zero_transparency_,
                const bool               prefer_speed_,
                const bool               optimize_slack_)
{
  const bool try_zero =
    (allow_zero_transparency_ &&
     (pc_.bpp() < BPP_16) &&
     ::can_use_zero_transparency(b_,pc_));

  if(!try_zero)
    {
      ::pack_with_mode(b_,pc_,false,optimize_slack_,pdat_);
      return false;
    }

  ByteVec regular_pdat;
  ByteVec zero_pdat;

  ::pack_with_mode(b_,pc_,false,false,regular_pdat);
  ::pack_with_mode(b_,pc_,true,false,zero_pdat);

  bool use_zero = false;
  if(prefer_speed_)
    {
      const uint64_t reg_cost =
        CelPacker::estimate_madam_cost(regular_pdat,pc_.bpp(),b_.h,false);
      const uint64_t zero_cost =
        CelPacker::estimate_madam_cost(zero_pdat,pc_.bpp(),b_.h,true);
      use_zero = (zero_cost < reg_cost);
    }
  else
    {
      use_zero = (zero_pdat.size() < regular_pdat.size());
    }

  if(optimize_slack_)
    ::pack_with_mode(b_,pc_,use_zero,true,pdat_);
  else
    pdat_ = std::move(use_zero ? zero_pdat : regular_pdat);

  return use_zero;
};
