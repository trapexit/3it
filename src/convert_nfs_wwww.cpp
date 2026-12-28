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

#include "byte_reader.hpp"

#include "fmt.hpp"

#include <vector>


// https://3dodev.com/documentation/file_formats/games/nfs


void
convert::nfs_wwww_to_bitmap(cspan<uint8_t>  data_,
                            BitmapVec      &bitmaps_)
{
  ByteReader br;
  uint32_t chunk_count;

  if(data_.size() < 8)
    throw fmt::exception("NFS wwww file is truncated: {} bytes",data_.size());

  br.reset(data_);

  br.skip(4); // "wwww"
  chunk_count = br.u32be();
  if(chunk_count > ((data_.size() - 8) / sizeof(uint32_t)))
    throw fmt::exception("NFS wwww entry count {} exceeds file size {}",
                         chunk_count,data_.size());

  std::vector<uint32_t> offsets(chunk_count);
  for(uint32_t i = 0; i < chunk_count; i++)
    offsets[i] = br.u32be();

  for(uint32_t i = 0; i < chunk_count; i++)
    {
      const size_t start_offset = offsets[i];
      if(start_offset == 0)
        continue;

      uint32_t next_idx = (i + 1);
      while((next_idx < chunk_count) && (offsets[next_idx] == 0))
        next_idx++;

      const size_t end_offset =
        ((next_idx < chunk_count) ? static_cast<size_t>(offsets[next_idx]) : data_.size());

      if((start_offset > data_.size()) ||
         (end_offset > data_.size()) ||
         (end_offset < start_offset))
        {
          fmt::print(" * WARNING - invalid NFS wwww entry range [{},{}): size={}\n",
                     start_offset,end_offset,data_.size());
          continue;
        }

      cspan<uint8_t> data = data_(start_offset,end_offset);
      try
        {
          convert::to_bitmap(data,bitmaps_);
        }
      catch(const std::system_error &e_)
        {
          fmt::print(" * WARNING - {} ({}): offset={}\n",e_.what(),e_.code().message(),data.off());
        }
      catch(const std::runtime_error &e_)
        {
          fmt::print(" * WARNING - {}: offset={}\n",e_.what(),data.off());
        }
    }
}
