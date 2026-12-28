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

#include "bitmap.hpp"
#include "byteswap.hpp"
#include "bytevec.hpp"
#include "convert.hpp"
#include "filerw.hpp"
#include "options.hpp"
#include "read_file.hpp"
#include "template.hpp"

#include "fmt.hpp"

#include <filesystem>
#include <cstring>

namespace fs = std::filesystem;


namespace l
{
  static
  fs::path
  generate_filepath(const fs::path  src_filepath_,
                    const fs::path  dst_filepath_,
                    const Bitmap   &bitmap_)
  {
    fs::path filepath;
    std::unordered_map<std::string,std::string> extra =
      {
        {"bpp","16"},
        {"w",fmt::to_string(bitmap_.w)},
        {"h",fmt::to_string(bitmap_.h)},
        {"index",bitmap_.get("index","0")},
        {"_index",bitmap_.has("index") ? "_" + bitmap_.get("index") : ""},
        {"_name",bitmap_.has("name") ? "_" + bitmap_.get("name") : ""}
      };

    filepath = resolve_path_template(src_filepath_,
                                     dst_filepath_,
                                     ".lrform",
                                     extra);

    return filepath;
  }

  static
  bool
  to_lrform(const fs::path          &input_filepath_,
            const Options::ToLRFORM &opts_)
  {
    BitmapVec bitmaps;
    bool success = true;

    convert::to_bitmap(input_filepath_,bitmaps);
    if(bitmaps.empty())
      throw fmt::exception("failed to convert");

    for(auto &bitmap : bitmaps)
      {
        int rv;
        FileRW f;
        ByteVec pdat;
        fs::path output_filepath;

        if(bitmap.h & 0x1)
          {
            bitmap.h--;
            fmt::print(" - WARNING - LRFORM images need to be an even number of vertical lines"
                       ": truncating from {} to {} lines\n",
                       bitmap.h + 1,
                       bitmap.h);
          }

        output_filepath = l::generate_filepath(input_filepath_,
                                               opts_.output_path,
                                               bitmap);

        rv = f.open_write_trunc(output_filepath);
        if(rv < 0)
          {
            fmt::print(" - ERROR - {}: {}\n",output_filepath,strerror(-rv));
            success = false;
            continue;
          }

        convert::bitmap_to_uncoded_unpacked_lrform_16bpp(bitmap,pdat);

        f.w(pdat);
        if(f.error() || (f.close() < 0))
          {
            fmt::print(" - ERROR - {}: failed writing file\n",output_filepath);
            success = false;
            continue;
          }

        fmt::print(" - {}\n",output_filepath);
      }

    return success;
  }

  static
  bool
  same_extension(const fs::path          &filepath_,
                 const Options::ToLRFORM &opts_)
  {
    if(opts_.ignore_target_ext == false)
      return false;
    if(filepath_.has_extension() == false)
      return false;

    return (filepath_.extension() == ".lrform");
  }

  static
  bool
  handle_file(const fs::path          &filepath_,
              const Options::ToLRFORM &opts_)
  {
    fmt::print("{}:\n",filepath_);

    if(l::same_extension(filepath_,opts_))
      {
        fmt::print(" - WARNING - skipping file with target extension\n");
        return true;
      }

    try
      {
        return l::to_lrform(filepath_,opts_);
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

  static
  bool
  handle_dir(const fs::path          &dirpath_,
             const Options::ToLRFORM &opts_)
  {
    bool success = true;

    for(const fs::directory_entry &de : fs::recursive_directory_iterator(dirpath_))
      {
        if(!de.is_regular_file())
          continue;

        if(!l::handle_file(de.path(),opts_))
          success = false;
      }

    return success;
  }
}

namespace SubCmd
{
  void
  to_lrform(const Options::ToLRFORM &opts_)
  {
    bool success = true;

    for(auto const &filepath : opts_.filepaths)
      {
        fs::directory_entry de(filepath);

        if(de.is_regular_file())
          {
            if(!l::handle_file(de.path(),opts_))
              success = false;
          }
        else if(de.is_directory())
          {
            if(!l::handle_dir(de.path(),opts_))
              success = false;
          }
      }

    if(!success)
      throw fmt::exception("one or more LRFORM conversions failed");
  }
}
