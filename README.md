# 3it: 3DO Image Tool

An all purpose 3DO image conversion tool. Can convert to and from JPEG, PNG,
BMP, 3DO CEL, 3DO Banner, 3DO ANIM, 3DO IMAG, NFS 3SH, and NFS wwww formats.
Supports coded and uncoded, packed and unpacked, linear and lrform CELs.


## Usage

```
$ 3it --help
3it: 3DO Image Tool
Usage: 3it [OPTIONS] SUBCOMMAND

Options:
  -h,--help                   Print this help message and exit
    --help-all

Subcommands:
  info                        prints info about the file
  to-cel                      convert image to CEL
  to-banner                   convert image to banner
  to-imag                     convert image to IMAG
  to-lrform                   convert image to raw LRFORM
  to-nfs-shpm                 convert image to NFS SHPM
  to-bmp                      convert image to BMP
  to-png                      convert image to PNG
  to-jpg                      convert image to JPG
  list-chunks                 list 3DO file chunks
  dump-packed-instructions, dpi
                              print out a packed CEL's instruction list
  version                     print 3it version
  docs                        print links to relevant documentation

$ 3it to-cel --help
...
```

All subcommands have their own help and arguments. Use `--help` or
`--help-all` to see all available options.


## Notes

* All images are first converted to RGBA8888 before converting to the
  target format.
* No dithering is done by 3it when reducing bit depth.
* IMAG decoding applies embedded single-image and per-scanline VDL
  palettes. Other image types continue to assume the fixed display CLUT.
* When converting to coded (paletted) formats the number of colors
  will be checked. The transparent color is not included.
* The 3DO CEL renderer has many features. A good number of them are
  rarely used. As such 3it does not support all permutations of
  options when converting to or from supported formats. If an image
  looks wrong please file a
  [ticket](https://github.com/trapexit/3it/issues) and include as much
  information as you can including program arguments and the original
  source file.


## File Types

### CEL

`to-cel` converts images into 3DO CEL files (coded/uncoded, packed/unpacked,
linear/LRFORM, 1/2/4/6/8/16bpp). All boolean flags in `to-cel` accept `true`
or `false` (for example `--packed true`).

#### Default Packing & Hardware-Safe Optimizations

These behaviors are enabled automatically because they are lossless and
compatible with standard 3DO `LoadCel()` / `DrawCels()` rendering (verified on
physical Sanyo TRY hardware):

* **Optimal per-row DP packing**: Packed rows are encoded using dynamic
  programming to choose the globally minimum-bit combination of
  `PACK_LITERAL`, `PACK_PACKED`, `PACK_TRANSPARENT`, and trailing `PACK_EOL`.
* **Safe EOL-spill elimination**: On non-last rows where the 2-bit `PACK_EOL`
  terminator alone spills into a new 32-bit word, the spill word is omitted
  when the next row's offset header starts with `00` (0 bits remaining) or `0`
  (1 bit remaining). The final row always retains an explicit `PACK_EOL`.
* **Zero-cost slack optimization**: Unused 32-bit padding bits at the end of a
  row (including the final row) are spent to replace `BGND=0` literal-zero
  transparent pixels with `PACK_TRANSPARENT` / `PACK_EOL` and reduce total
  packet count without increasing row byte size. During `--find-smallest`
  search this pass is deferred until the winning candidate is chosen.
* **Hardware-safe PLUT sizing**: 1bpp and 2bpp coded PLUTs are padded to 8
  entries (16 bytes) to match MADAM's 4-word `LDPLUT` DMA fetch.
* **Hardware-accurate uncoded 8bpp (`PRE0_REP8`)**: Uncoded 8bpp CELs set
  `PRE0_REP8=1` with `PRE1_TLLSB_PDC0` (`b5 = (b2 << 3) | (b2 << 1) | (b2 & 1)`).
  In `--find-smallest`, uncoded 8bpp is only chosen when the source colors are
  losslessly representable in RGB332+REP8 (unless `--allow-lossy true` is set).
* **Lossless 8bpp coded AMV**: Images with 33–256 RGB0555 colors that can be
  covered by `<= 32` PLUT base colors scaled by `m/8` (`m = 1..8`) can be
  encoded as 8bpp coded CELs with `ccb_PPMPC = 0x3F003F00` (`MS=PIN, DF=8`).
* **Superclipping enabled by default**: `CCB_ACSC | CCB_ALSC` are set by
  default so off-screen / partially clipped CELs skip invisible spans in
  hardware.
* **Zero-transparency (`BGND=0`)**: When a sprite has transparent pixels and no
  opaque `0` pixel value, `to-cel` evaluates `BGND=0` (and unpacked `BGND=0` in
  `--find-smallest`) whenever it improves size (or MADAM speed in `--optimize
  speed`).

#### Search & Optimization Target Options

* `--find-smallest {regular,rotation}`: Evaluates valid BPP / coded / packed
  combinations (and `{0, 90, 180, 270}` degree rotations in `rotation` mode),
  accounting for both `PDAT` and `PLUT` sizes.
* `--optimize {size,speed}` (default `size`):
  * `size` minimizes total CEL file size.
  * `speed` minimizes a hardware-calibrated MADAM render-cost estimate
    (DRAM word fetches, packet transitions, `BGND=0` vs `PACK_TRANSPARENT`
    skipping, and bounding-box area). On contiguous transparent runs it favors
    `PACK_TRANSPARENT` (`BGND=1`); on 1-pixel checkerboard transparency it
    favors `BGND=0` / unpacked (avoiding fragmented packet overhead); when
    combined with `--split-sparse true` it splits hollow frames even when
    multi-CCB headers add bytes, because skipping hollow interiors yields up
    to ~2.8× faster hardware draws.
* `--allow-lossy true` (default `false`): Allows `--find-smallest` to select
  lossy RGB332 uncoded 8bpp even when the input colors are not exact RGB332.

#### Atypical / Opt-In Optimization Flags

The flags below can produce significantly smaller or faster CELs, but emit
non-default CCB transforms, custom `ccb_PPMPC` / PLUT-bit-15 color math, or
linked multi-CCB `.cel` files. Only enable them when your 3DO rendering path
respects the corresponding CCB fields (`LoadCel()` + `DrawCels()` handles all
of them out of the box, and `3it` itself reconstructs integer CCB transforms,
shared/packed PLUT banks, dual-PMODE PIXC math, and linked multi-CCB chains
when decoding CELs back to images):

* `--auto-transform true` (default `false`): Writes the CCB origin and affine
  matrix (`ccb_X`, `ccb_Y`, `ccb_hdx`, `ccb_hdy`, `ccb_vdx`, `ccb_vdy`) so
  rotated (or flipped) CELs draw upright without caller-side rotation math.
  *Caveat*: Callers that overwrite `ccb_hdx`/`ccb_vdy` directly (e.g. `MapCel`)
  will clobber the counter-rotation.
* `--allow-vflip true` (default `false`): Requires `--find-smallest rotation
  --auto-transform true`. Also searches vertically reflected orientations
  (`ccb_vdy = -1`, etc.), which can recover extra 4-byte EOL-spill trims when
  an EOL-spill row sits at the bottom of the image.
* `--trim true` (default `false`): Crops fully transparent outer margins and
  stores the crop offset in `ccb_X` / `ccb_Y`.
  *Caveat*: Callers positioning the CEL should add to `ccb_X`/`ccb_Y` rather
  than overwriting them.
* `--collapse-scale true` (default `false`): Detects whole-image uniform
  integer block scaling (`kx × ky`), stores the downsampled bitmap, and sets
  `ccb_hdx = kx`, `ccb_vdy = ky`.
* `--collapse-runs true` (default `false`): Generalizes scaling to non-uniform
  repeated row/column spans (such as 3-slice pillars/dialogs or 9-slice UI
  panels), emitting linked CCBs where repeated spans are stored as 1-row or
  1-column CELs scaled via `ccb_vdy`/`ccb_hdx` (sharing PLUTs when identical).
  Emitted only when strictly better than a single CCB.
  *Caveat*: Emits a linked multi-CCB `.cel`; callers must draw the entire CCB
  chain (`DrawCels(head)`) and offset every CCB in the chain when moving it.
* `--split-sparse true` (default `false`): Recursively splits sparse or hollow
  images (empty row/column gaps, hollow HUD frames, L-shapes, disconnected
  islands) into linked 2D multi-CCB pieces, sharing PLUTs when identical.
  Emitted only when strictly smaller (in `size` mode) or faster (in `speed`
  mode) than a single CCB.
  *Caveat*: Emits a linked multi-CCB `.cel`.
* `--split-bands true` (default `false`): Splits mixed-complexity or high-color
  images horizontally into linked multi-CCB bands (at natural palette-tier
  boundaries or uniform 2/4/8-band slices) so each band can select its own
  optimal BPP and 32-color PLUT (for example, keeping 2bpp text bands and 4bpp
  / 6bpp artwork bands instead of forcing the entire image to 16bpp).
  *Caveat*: Emits a linked multi-CCB `.cel`.
* `--pack-pluts true` (default `false`): When emitting linked multi-CCB files
  (`--split-sparse`, `--collapse-runs`, `--split-bands`), packs distinct
  1bpp/2bpp/4bpp palettes into the unused slots of a preceding CCB's
  hardware-loaded PLUT using `CCB_PLUTA` and `CCB_LDPLUT=0`. Respects MADAM's
  exact `LDPLUT` DMA fetch width (8 entries for 1/2bpp, 16 for 4bpp, 32 for
  6/8bpp).
  *Caveat*: Relies on hardware PLUT RAM persistence across linked CCBs; do not
  reorder or draw individual sub-CCBs out of sequence.
* `--dual-pmode true` (default `false`): Enables dual-PMODE PIXC palette
  expansion (both encoded and decoded by `3it` and verified on Sanyo TRY):
  * **6bpp coded (33–64 lossless colors)**: Uses bit 5 of each 6bpp pixel to
    select `P0` (lower 16 bits of `ccb_PPMPC` = `0x1F00`, 1×) vs `P1` (upper 16
    bits = best `m/8`, `m/16`, or `(1 + m/8)` boost via `2S=PDC`).
  * **8bpp coded AMV dual-DF (33–256 lossless colors)**: When single-PMODE
    `m/8` cannot cover the palette in 32 bases, uses PLUT entry bit 15 to
    select `P0` (lower 16 bits `0x3F00`, `m/8`) vs `P1` (upper 16 bits
    `0x3C00`, `m/16`), setting `CCB_NOBLK` when opaque black (`0x0000`) is
    present.
  * *Caveat*: Embeds color reconstruction in `ccb_PPMPC` (and PLUT bit 15 for
    8bpp), so callers cannot overwrite `ccb_PPMPC` at runtime (e.g. for
    translucency/fades) without altering colors.

#### Hardware Notes on Manual CCB Flags

* `--ccb-maria set` disables MADAM's pixel-replication fill on scaled CELs
  (leaving gaps on >1× scaling) and showed no measurable speedup on 1:1 sprites
  on Sanyo TRY hardware; `3it` leaves it unset by default.
* On real 3DO hardware, uncoded 16bpp `0x8000` (PMODE=1, RGB=0,0,0) is still
  treated as transparent when `CCB_BGND=0`, so opaque black requires `BGND=1`.

#### CEL Examples

```
# Best single-CCB lossless size (standard callers)
3it to-cel --find-smallest regular sprite.png -o sprite.cel

# Best single-CCB size with auto-rotation, margin trim, and uniform scale collapse
3it to-cel --find-smallest rotation --auto-transform true --trim true --collapse-scale true sprite.png -o sprite.cel

# Maximize compression for UI panels / hollow HUDs / mixed-BPP screens (linked multi-CCB)
3it to-cel --find-smallest rotation --auto-transform true --collapse-runs true --split-sparse true --split-bands true --pack-pluts true --dual-pmode true screen.png -o screen.cel

# Optimize for MADAM rendering speed (e.g., hollow HUD overlay)
3it to-cel --find-smallest regular --optimize speed --split-sparse true hud.png -o hud.cel
```

### IMAG

`to-imag` supports seven encodings selected with `--mode`:

* `fixed` writes the traditional 16-bit LRFORM image using the fixed
  display CLUT. This remains the default.
* `v480` writes a spatial 320x480 16-bit LRFORM image using the fixed display
  CLUT. All 480 source rows remain distinct. The IMAG does not embed a VDL and
  requires an external `VDL_480RES` display path; it is not compatible with
  the SDK's ordinary `LoadImage()` display path.
* `vdl` writes 16-bit LRFORM data with one custom VDL palette for the
  complete image.
* `xvdl` writes 16-bit LRFORM data with one custom VDL palette per
  logical scanline.
* `v480-vdl` is the 320x480 spatial form of `vdl`. Its VDL record selects
  480-resolution DMA and disables vertical interpolation.
* `v480-xvdl` is the 320x480 spatial form of `xvdl`, with one custom palette
  per spatial row and the same 480-resolution VDL controls.
* `z24` writes two 15-bit samples per logical pixel in the 32-bit paired-line
  format used by the 24-bit slideshow example. The IMAG does not embed a VDL:
  the slideshow's external 480/576-line VDL places the samples in the two
  display fields and enables vertical interpolation. The displayed component
  is the truncated average of the two programmed CLUT values, which reconstructs
  the logical 8-bit value exactly.

Custom VDL modes accept `--palette legacy` (the default SDK-compatible
box-population-length selection) or `--palette modern` (a deterministic
error-reducing refinement of the legacy palette).

Examples:

```
3it to-imag source.png --mode vdl --palette legacy -o source_1vdl.imag
3it to-imag source.png --mode xvdl --palette modern -o source_xvdl.imag
3it to-imag source_320x480.png --mode v480 -o source_480.imag
3it to-imag source_320x480.png --mode v480-vdl -o source_480_vdl.imag
3it to-imag source_320x480.png --mode v480-xvdl -o source_480_xvdl.imag
3it to-png source_480.imag -o source_320x480.png
3it to-imag source.png --mode z24 -o source_z24.imag
```

The 16-bit LRFORM modes require an even image height; all three `v480` modes
additionally require an exact 320x480 input. They store spatial vertical detail
rather than the paired color samples used by `z24`. The application must place
the image in the field buffers expected by its `VDL_480RES` setup. The custom
VDL records are included for palette/control data, but the application still
has to install and patch its 480-line display path; the SDK's ordinary
`LoadImage()` path does not do this. `z24` is intended for static displays using
the matching slideshow VDL; ordinary cels do not render normally into that
double-height framebuffer.

### LRFORM

It is common to use IMAG files as a background that is used to clear
the screen between screen updates by leveraging SPORT VRAM -> VRAM
copying. However, due to alignment requirements and needing to read
data off of a CDROM the `LoadImage()` function utilizes more resources
than needed. Especially given LoadImage were never expanded to support
anything but 320x240 @ 16bpp LRFORM images.

Having a raw LRFORM file allows the user to load it using
LoadFile and saves on resources. See [LoadImage's
code](https://github.com/trapexit/portfolio_os/blob/master/src/libs/lib3DO/DisplayUtils/LoadImage.c)
for more details.


```C
int memflags;
int filesize;
char *image;
char *filename = "image.lrform";

memflags = (MEMTYPE_TRACKSIZE|MEMTYPE_STARTPAGE|MEMTYPE_VRAM);
image    = LoadFile(filename,&filesize,memflags);
```

## Output Filename Templates

Any command with an `--output-path` option supports templating to make
scripting easier. It uses a currly brace notation such as
`{foo}`. Below is a list of supported values per subcommand.

All support:

* {filepath}: Full original input filepath.
* {dirpath}: Parent path of {filepath} if it has one. "." otherwise.
* {filename}: Just the filename without dirpath or extension.
* {origext}: The original filepath's extension. Includes prefixed '.'.
* {ext}: The standard extension for the target file.
* {_name}: If supported by the input the internal name for the
  image. Prefixed with "_". Otherwise "".
* {index}: The index of the image if the input had multiple images.
* {_index}: The index prefixed with "_" if input had multiple
  images. Otherwise "".
* {w}: Width of the output image.
* {h}: Height of the output image.

### to-cel

* {coded}: "coded" if coded else "uncoded".
* {packed}: "packed" if packed else "unpacked".
* {lrform}: "lrform" if lrform else "linear".
* {_lrform}: "_lrform" if lrform otherwise "".
* {bpp}: The CEL bits per pixel.
* {flags}: CCB flags in hex.
* {pixc}: CCB PIXC/PPMPC in hex.
* {rotation}: "0", "90", "180", or "270"


### to-banner

* {bpp}: Always 16.


### Others

No extras.


## TODO

* dump APPSCRN from ISO
* dump-chunks
* concat-chunks
* to ANIM
* ability to write text chunks
* figure out NFS HSPT chunk
* ability to write NFS wwww files
* Other game formats


## Documentation

* https://3dodev.com
* https://3dodev.com/documentation/file_formats
* https://3dodev.com/documentation/development/opera/pf25/ppgfldr/ggsfldr/gpgfldr/3gpg
* https://3dodev.com/documentation/development/opera/pf25/ppgfldr/ggsfldr/gpgfldr/5gpg
* https://3dodev.com/documentation/development/opera/pf25/ppgfldr/ggsfldr/gpgfldr/00gpg1


## Other Links

* 3DO Dev Repo: https://3dodev.com
* 3DO Disc Tool: https://github.com/trapexit/3dt
* 'Modern' 3DO DevKit: https://github.com/trapexit/3do-devkit
