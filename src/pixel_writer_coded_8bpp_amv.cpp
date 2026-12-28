#include "pixel_writer_coded_8bpp_amv.hpp"

#include "ccb_flags.hpp"
#include "clamp.hpp"
#include "pixel_writer_rgba8888.hpp"
#include "scale.hpp"

void
PixelWriterCoded8bppAMV::init(Bitmap &b_,
                              PLUT    plut_,
                              u32     pdv0_,
                              u32     pdv1_,
                              u32     ccb_flags_)
{
  PixelWriterRGBA8888::init(b_);
  _plut      = plut_;
  _pdv0      = pdv0_;
  _pdv1      = ((pdv1_ == 0xFFFFFFFFu) ? pdv0_ : pdv1_);
  _ccb_flags = ccb_flags_;
}

void
PixelWriterCoded8bppAMV::write(const u32 p_)
{
  u32 r,g,b;
  u32 amv;
  u16 rgb;

  rgb = _plut.at(p_ & 0x1F);
  amv = (((p_ >> 5) & 0x7) + 1);

  bool use_p1;
  const u32 pover = (_ccb_flags & CCB_POVER_MASK);
  if(pover == PMODE_ZERO)
    use_p1 = false;
  else if(pover == PMODE_ONE)
    use_p1 = true;
  else
    use_p1 = ((rgb & 0x8000) != 0);

  const u32 pdv = (use_p1 ? _pdv1 : _pdv0);

  r = ((rgb >> 10) & 0x1F);
  g = ((rgb >>  5) & 0x1F);
  b = ((rgb >>  0) & 0x1F);

  if(pdv != 0)
    {
      r = ((r * amv) / pdv);
      g = ((g * amv) / pdv);
      b = ((b * amv) / pdv);
    }

  // FIXME: clamping is optional
  r = clamp_u5(r);
  g = clamp_u5(g);
  b = clamp_u5(b);

  r = scale_u5_to_u8(r);
  g = scale_u5_to_u8(g);
  b = scale_u5_to_u8(b);

  PixelWriterRGBA8888::write_rgba(r,g,b,0xFF);
}

void
PixelWriterCoded8bppAMV::write_transparent(const u32 count_)
{
  for(u32 i = 0; i < count_; i++)
    PixelWriterRGBA8888::write_rgba(0,0,0,0);
}
