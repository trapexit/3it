#include "filerw.hpp"

#include <cstdint>
#include <errno.h>


FileRW::FileRW()
  : _file(NULL),
    _io_err(false)
{

}

FileRW::~FileRW()
{
  close();
}

int
FileRW::open(char const *filepath_,
             char const *mode_)
{
  if(_file != NULL)
    close();

  _io_err = false;
  _file = fopen(filepath_,mode_);

  return ((_file == NULL) ? -errno : 0);
}

int
FileRW::open(std::string const &filepath_,
             std::string const &mode_)
{
  return open(filepath_.c_str(),mode_.c_str());
}

int
FileRW::open(std::filesystem::path const &filepath_,
             std::string const           &mode_)
{
  return open(filepath_.string(),mode_);
}

int
FileRW::open_write_trunc(std::string const &filepath_)
{
  return open(filepath_,"w+b");
}

int
FileRW::open_write_trunc(std::filesystem::path const &filepath_)
{
  return open_write_trunc(filepath_.string());
}

int
FileRW::close()
{
  int rv;

  if(_file == NULL)
    return 0;

  rv = fclose(_file);
  _file = NULL;
  if(rv != 0)
    {
      _io_err = true;
      return -errno;
    }

  return 0;
}

bool
FileRW::eof() const
{
  if(_file)
    return feof(_file);
  return true;
}

bool
FileRW::error() const
{
  if(_file)
    return (_io_err || (ferror(_file) != 0));
  return true;
}

uint64_t
FileRW::tell() const
{
  if(_file == NULL)
    return 0;
#if defined(_WIN32)
  const __int64 pos = _ftelli64(_file);
#else
  const off_t pos = ftello(_file);
#endif
  return ((pos < 0) ? 0 : static_cast<uint64_t>(pos));
}

void
FileRW::seek(const uint64_t idx_)
{
  if(_file == NULL)
    {
      _io_err = true;
      return;
    }
#if defined(_WIN32)
  if(_fseeki64(_file,static_cast<__int64>(idx_),SEEK_SET) != 0)
    _io_err = true;
#else
  if(fseeko(_file,static_cast<off_t>(idx_),SEEK_SET) != 0)
    _io_err = true;
#endif
}

uint64_t
FileRW::_r(void           *p_,
           const uint64_t  count_)
{
  if(_file == NULL)
    return 0;

  return fread(p_,1,count_,_file);
}

uint64_t
FileRW::_w(const void     *p_,
           const uint64_t  count_)
{
  if(_file == NULL)
    {
      _io_err = true;
      return 0;
    }

  const uint64_t rv = fwrite(p_,1,count_,_file);
  if(rv != count_)
    _io_err = true;

  return rv;
}
