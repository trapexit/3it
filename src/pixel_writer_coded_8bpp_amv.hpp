#pragma once

#include "pixel_writer_rgba8888.hpp"

#include "plut.hpp"

class PixelWriterCoded8bppAMV : public PixelWriterRGBA8888
{
protected:
  PLUT _plut;
  u32  _pdv0;
  u32  _pdv1;
  u32  _ccb_flags;

public:
  void init(Bitmap &b, PLUT plut, u32 pdv0, u32 pdv1 = 0xFFFFFFFFu, u32 ccb_flags = 0);

public:
  virtual void write(const u32 p);
  virtual void write_transparent(const u32 count);
};
