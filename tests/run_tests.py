#!/usr/bin/env python3
import glob
import os
import struct
import subprocess
import sys
import tempfile
import zlib

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BIN = os.path.abspath(sys.argv[1]) if len(sys.argv) > 1 else os.path.join(REPO_ROOT, "build", "3it")


def u5_to_u8(v):
    return (v << 3) | (v >> 2)


def write_png(path, w, h, pixels_rgba):
    def chunk(tag, data):
        return (
            struct.pack(">I", len(data))
            + tag
            + data
            + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)
        )

    raw = bytearray()
    for y in range(h):
        raw.append(0)
        for x in range(w):
            raw.extend(pixels_rgba[y * w + x])
    ihdr = struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)
    payload = (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", ihdr)
        + chunk(b"IDAT", zlib.compress(bytes(raw)))
        + chunk(b"IEND", b"")
    )
    with open(path, "wb") as f:
        f.write(payload)


def read_png_rgba(path):
    with open(path, "rb") as f:
        data = f.read()
    assert data[:8] == b"\x89PNG\r\n\x1a\n", f"invalid PNG signature: {path}"
    pos = 8
    w = h = 0
    idat = bytearray()
    while pos < len(data):
        ln = struct.unpack(">I", data[pos : pos + 4])[0]
        tag = data[pos + 4 : pos + 8]
        body = data[pos + 8 : pos + 8 + ln]
        pos += 12 + ln
        if tag == b"IHDR":
            w, h, bd, ct, _, _, _ = struct.unpack(">IIBBBBB", body)
            assert bd == 8 and ct == 6, f"unexpected PNG format bd={bd} ct={ct}"
        elif tag == b"IDAT":
            idat.extend(body)
        elif tag == b"IEND":
            break
    raw = zlib.decompress(bytes(idat))
    stride = w * 4
    out = []
    prev = bytearray(stride)
    idx = 0
    for _ in range(h):
        ftype = raw[idx]
        idx += 1
        row = bytearray(raw[idx : idx + stride])
        idx += stride
        if ftype == 1:
            for i in range(4, stride):
                row[i] = (row[i] + row[i - 4]) & 0xFF
        elif ftype == 2:
            for i in range(stride):
                row[i] = (row[i] + prev[i]) & 0xFF
        elif ftype == 3:
            for i in range(stride):
                a = row[i - 4] if i >= 4 else 0
                b = prev[i]
                row[i] = (row[i] + ((a + b) >> 1)) & 0xFF
        elif ftype == 4:
            for i in range(stride):
                a = row[i - 4] if i >= 4 else 0
                b = prev[i]
                c = prev[i - 4] if i >= 4 else 0
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                pr = a if (pa <= pb and pa <= pc) else (b if pb <= pc else c)
                row[i] = (row[i] + pr) & 0xFF
        elif ftype != 0:
            raise AssertionError(f"unsupported PNG filter {ftype}")
        prev = row
        for x in range(w):
            px = tuple(row[x * 4 : x * 4 + 4])
            out.append((0, 0, 0, 0) if px[3] == 0 else px)
    return w, h, out


def run(args, expect_rc=0):
    p = subprocess.run([BIN] + args, capture_output=True, text=True, timeout=20)
    for stream in (p.stdout, p.stderr):
        assert "AddressSanitizer" not in stream, f"ASan failure on {args}:\n{stream}"
        assert "runtime error:" not in stream, f"UBSan failure on {args}:\n{stream}"
    if expect_rc is not None:
        assert p.returncode == expect_rc, (
            f"expected rc={expect_rc}, got {p.returncode} for {args}\n"
            f"stdout:\n{p.stdout}\nstderr:\n{p.stderr}"
        )
    return p.stdout, p.stderr


def test_examples(tmp):
    for f in sorted(glob.glob(os.path.join(REPO_ROOT, "examples", "*"))):
        run(["info", f], expect_rc=0)
        run(["to-png", f, "-o", os.path.join(tmp, "{filename}_{origext}{_index}{_name}.png")], expect_rc=0)
        if f.endswith(".cel") and "_packed_" in os.path.basename(f):
            run(["dpi", f], expect_rc=0)


def test_banner_and_lrform(tmp):
    px = [(u5_to_u8((x + y) & 31), u5_to_u8((x * 3) & 31), u5_to_u8((y * 5) & 31), 255)
          for y in range(240) for x in range(320)]
    src = os.path.join(tmp, "b320.png")
    ban = os.path.join(tmp, "b320.banner")
    lrf = os.path.join(tmp, "b320.lrform")
    rt_ban = os.path.join(tmp, "rt_ban.png")
    rt_lrf = os.path.join(tmp, "rt_lrf.png")
    write_png(src, 320, 240, px)

    out, _ = run(["to-banner", src, "-o", ban])
    assert "WARNING" not in out, f"unexpected warning on 320x240 banner: {out}"
    info_out, _ = run(["info", ban])
    assert "height: 240" in info_out and "width: 320" in info_out, info_out

    run(["to-png", ban, "-o", rt_ban])
    assert read_png_rgba(rt_ban) == (320, 240, px)

    run(["to-lrform", src, "-o", lrf])
    info_lrf, _ = run(["info", lrf])
    assert "w: 320" in info_lrf and "h: 240" in info_lrf, info_lrf
    run(["to-png", lrf, "-o", rt_lrf])
    assert read_png_rgba(rt_lrf) == (320, 240, px)


def test_cel_optimizations_and_roundtrips(tmp):
    # 1. Dual-PMODE 6bpp (60 colors + opaque black + transparency) & P0/P1 info order
    cols = []
    for i in range(2, 32):
        r, g, b = i, ((i * 2) % 30) | 2, ((i * 4) % 30) | 2
        cols.append((u5_to_u8(r), u5_to_u8(g), u5_to_u8(b), 255))
        cols.append((u5_to_u8(r >> 1), u5_to_u8(g >> 1), u5_to_u8(b >> 1), 255))
    cols.append((0, 0, 0, 255))
    cols.append((0, 0, 0, 0))
    px64 = [cols[(x + y * 7) % len(cols)] for y in range(16) for x in range(16)]
    p64 = os.path.join(tmp, "dual6.png")
    c64 = os.path.join(tmp, "dual6.cel")
    rt64 = os.path.join(tmp, "dual6_rt.png")
    write_png(p64, 16, 16, px64)
    run(["to-cel", "--find-smallest", "regular", "--dual-pmode", "true", p64, "-o", c64])
    info_out, _ = run(["info", c64])
    assert "P0 MF: 0b111 (PMV = 8)" in info_out and "P1 MF: 0b011 (PMV = 4)" in info_out, info_out
    run(["to-png", c64, "-o", rt64])
    assert read_png_rgba(rt64) == (16, 16, px64)

    # 2. Rotation template + auto-transform + allow-vflip + collapse-scale round-trip
    stripes = []
    for y in range(32):
        for x in range(64):
            bx, by = x // 2, y // 2
            idx = ((bx % 15) + 1) if by > 0 else (((bx + 7) % 15) + 16)
            stripes.append((u5_to_u8(idx), u5_to_u8(((idx * 3) % 30) + 1), u5_to_u8(((idx * 7) % 30) + 1), 255))
    p_str = os.path.join(tmp, "stripes.png")
    write_png(p_str, 64, 32, stripes)
    out, _ = run([
        "to-cel", "--find-smallest", "rotation", "--auto-transform", "true",
        "--allow-vflip", "true", "--collapse-scale", "true",
        p_str, "-o", os.path.join(tmp, "str_rot{rotation}.cel")
    ])
    cel_rot_files = glob.glob(os.path.join(tmp, "str_rot*.cel"))
    assert len(cel_rot_files) == 1
    assert os.path.basename(cel_rot_files[0]) in ("str_rot90.cel", "str_rot270.cel"), cel_rot_files[0]
    rt_str = os.path.join(tmp, "str_rt.png")
    run(["to-png", cel_rot_files[0], "-o", rt_str])
    assert read_png_rgba(rt_str) == (64, 32, stripes)

    # 3. Manual --rotation 90 --auto-transform true round-trip
    c_man = os.path.join(tmp, "man90.cel")
    rt_man = os.path.join(tmp, "man90_rt.png")
    run(["to-cel", "--rotation", "90", "--auto-transform", "true", "--packed", "true", p_str, "-o", c_man])
    run(["to-png", c_man, "-o", rt_man])
    assert read_png_rgba(rt_man) == (64, 32, stripes)

    # 4. Linked multi-CCB (--split-sparse, --collapse-runs, --split-bands, --pack-pluts) round-trips
    hollow = [
        (u5_to_u8(31), 0, 0, 255) if (x < 2 or x >= 62 or y < 2 or y >= 62) else (0, 0, 0, 0)
        for y in range(64) for x in range(64)
    ]
    p_hol = os.path.join(tmp, "hollow.png")
    c_hol = os.path.join(tmp, "hollow.cel")
    rt_hol = os.path.join(tmp, "hollow_rt.png")
    write_png(p_hol, 64, 64, hollow)
    run(["to-cel", "--find-smallest", "regular", "--optimize", "speed",
         "--split-sparse", "true", "--pack-pluts", "true", p_hol, "-o", c_hol])
    run(["to-png", c_hol, "-o", rt_hol])
    assert read_png_rgba(rt_hol) == (64, 64, hollow)

    # 9-slice panel for --collapse-runs
    panel = []
    for y in range(48):
        for x in range(64):
            border = (x < 4 or x >= 60 or y < 4 or y >= 44)
            panel.append((u5_to_u8(28), u5_to_u8(20), 0, 255) if border else (0, u5_to_u8(8), u5_to_u8(24), 255))
    p_pan = os.path.join(tmp, "panel.png")
    c_pan = os.path.join(tmp, "panel.cel")
    rt_pan = os.path.join(tmp, "panel_rt.png")
    write_png(p_pan, 64, 48, panel)
    run(["to-cel", "--find-smallest", "regular", "--collapse-runs", "true", "--pack-pluts", "true", p_pan, "-o", c_pan])
    run(["to-png", c_pan, "-o", rt_pan])
    assert read_png_rgba(rt_pan) == (64, 48, panel)

    # 5. External 32-entry PLUT on 4bpp CEL verifying valid chunk framing
    px20 = [(u5_to_u8((i + 1) & 31), u5_to_u8(((i * 3) + 1) & 31), u5_to_u8(((i * 7) + 1) & 31), 255)
            for i in range(20)]
    p20 = os.path.join(tmp, "p20.png")
    ext_cel = os.path.join(tmp, "ext32.cel")
    write_png(p20, 20, 4, px20 * 4)
    run(["to-cel", "--coded", "true", "--bpp", "6", p20, "-o", ext_cel])
    p4 = os.path.join(tmp, "p4.png")
    c4 = os.path.join(tmp, "c4_ext.cel")
    rt4 = os.path.join(tmp, "c4_rt.png")
    write_png(p4, 16, 4, px20[:4] * 16)
    run(["to-cel", "--coded", "true", "--bpp", "4", "--external-palette", ext_cel, p4, "-o", c4])
    run(["list-chunks", c4])
    with open(c4, "rb") as f:
        raw_c4 = f.read()
    pidx = raw_c4.find(b"PLUT")
    psz, pcnt = struct.unpack(">II", raw_c4[pidx + 4 : pidx + 12])
    assert psz == 12 + pcnt * 2 == len(raw_c4) - pidx
    run(["to-png", c4, "-o", rt4])
    assert read_png_rgba(rt4) == (16, 4, px20[:4] * 16)

    # 6. CCB_CCBPRE=0 (--ccb-ccbpre unset) packed & unpacked round-trip + dpi + info
    for packed in ("true", "false"):
        c_np = os.path.join(tmp, f"nopre_{packed}.cel")
        rt_np = os.path.join(tmp, f"nopre_{packed}.png")
        run(["to-cel", "--coded", "true", "--bpp", "4", "--packed", packed, "--ccb-ccbpre", "unset", p4, "-o", c_np])
        info_np, _ = run(["info", c_np])
        assert "bpp: 3 (4bpp)" in info_np, info_np
        if packed == "true":
            run(["dpi", c_np])
        run(["to-png", c_np, "-o", rt_np])
        assert read_png_rgba(rt_np) == (16, 4, px20[:4] * 16)

    # 7. Narrow (w=2, h=4) unpacked coded & uncoded CELs (2-word minimum scanline stride)
    narrow_px = [(u5_to_u8(28), 0, 0, 255), (0, u5_to_u8(28), 0, 255)] * 4
    p_nar = os.path.join(tmp, "narrow.png")
    write_png(p_nar, 2, 4, narrow_px)
    for coded, bpps in (("true", (1, 2, 4, 6, 8, 16)), ("false", (8, 16))):
        for bpp in bpps:
            c_nar = os.path.join(tmp, f"nar_{coded}_{bpp}.cel")
            rt_nar = os.path.join(tmp, f"nar_{coded}_{bpp}.png")
            run(["to-cel", "--coded", coded, "--packed", "false", "--bpp", str(bpp), p_nar, "-o", c_nar])
            run(["to-png", c_nar, "-o", rt_nar])
            if coded == "true" or bpp == 16:
                assert read_png_rgba(rt_nar) == (2, 4, narrow_px)

    # 8. LRFORM CEL (--lrform true) round-trip and WOFFSET10 stride check (w=16 -> woffset10=14)
    lrf_px = [(u5_to_u8((x + y) & 31), u5_to_u8((x * 2) & 31), u5_to_u8((y * 3) & 31), 255)
              for y in range(8) for x in range(16)]
    p_lrc = os.path.join(tmp, "lrf_cel.png")
    c_lrc = os.path.join(tmp, "lrf_cel.cel")
    rt_lrc = os.path.join(tmp, "lrf_cel_rt.png")
    write_png(p_lrc, 16, 8, lrf_px)
    run(["to-cel", "--coded", "false", "--packed", "false", "--lrform", "true", "--bpp", "16", p_lrc, "-o", c_lrc])
    info_lrc, _ = run(["info", c_lrc])
    assert "lrform: true" in info_lrc and "woffset10: 14" in info_lrc, info_lrc
    run(["to-png", c_lrc, "-o", rt_lrc])
    assert read_png_rgba(rt_lrc) == (16, 8, lrf_px)

    # 9. Lossless 8bpp coded AMV (>64 shaded colors from 16 RGB555 bases * 5 AMV multipliers)
    amv_cols = []
    for i in range(1, 17):
        br, bg, bb = (i * 2) & 31 or 8, ((i * 5) & 31) or 8, ((i * 7) & 31) or 8
        for m in (2, 4, 5, 6, 8):
            amv_cols.append((
                u5_to_u8(min(31, (br * m) >> 3)),
                u5_to_u8(min(31, (bg * m) >> 3)),
                u5_to_u8(min(31, (bb * m) >> 3)),
                255,
            ))
    amv_px = [amv_cols[(x + y * 11) % len(amv_cols)] for y in range(16) for x in range(16)]
    p_amv = os.path.join(tmp, "amv8.png")
    c_amv = os.path.join(tmp, "amv8.cel")
    rt_amv = os.path.join(tmp, "amv8_rt.png")
    write_png(p_amv, 16, 16, amv_px)
    run(["to-cel", "--find-smallest", "regular", p_amv, "-o", c_amv])
    info_amv, _ = run(["info", c_amv])
    assert "uncoded: false" in info_amv and "bpp: 5 (8bpp)" in info_amv, info_amv
    run(["to-png", c_amv, "-o", rt_amv])
    assert read_png_rgba(rt_amv) == (16, 16, amv_px)

    # 10. --split-bands multi-CCB round-trip (2-color header band + high-color gradient band)
    band_px = []
    for y in range(32):
        for x in range(32):
            if y < 16:
                band_px.append((u5_to_u8(30), 0, 0, 255) if (x & 1) else (0, u5_to_u8(30), 0, 255))
            else:
                band_px.append((u5_to_u8(x & 31), u5_to_u8(y & 31), u5_to_u8((x + y) & 31), 255))
    p_bnd = os.path.join(tmp, "bands.png")
    c_bnd = os.path.join(tmp, "bands.cel")
    rt_bnd = os.path.join(tmp, "bands_rt.png")
    write_png(p_bnd, 32, 32, band_px)
    run(["to-cel", "--find-smallest", "regular", "--split-bands", "true", p_bnd, "-o", c_bnd])
    run(["to-png", c_bnd, "-o", rt_bnd])
    assert read_png_rgba(rt_bnd) == (32, 32, band_px)

    # 11. Manual --rotation 90 with --trim and --collapse-scale (without --auto-transform)
    man_trim_px = []
    for y in range(16):
        for x in range(24):
            if 4 <= x < 20 and 2 <= y < 10:
                bx, by = (x - 4) // 4, (y - 2) // 2
                man_trim_px.append((u5_to_u8(4 + bx * 6), u5_to_u8(4 + by * 6), u5_to_u8(20), 255))
            else:
                man_trim_px.append((0, 0, 0, 0))
    p_mt = os.path.join(tmp, "man_trim.png")
    c_mt = os.path.join(tmp, "man_trim.cel")
    write_png(p_mt, 24, 16, man_trim_px)
    run(["to-cel", "--rotation", "90", "--trim", "true", "--collapse-scale", "true", p_mt, "-o", c_mt])
    info_mt, _ = run(["info", c_mt])
    assert "hdx: 0x00200000 (2.00)" in info_mt and "vdy: 0x00040000 (4.00)" in info_mt, info_mt

    # 12. 16bpp coded per-channel 3-bit RGB AMV + P-mode decode
    # CCB (80 bytes): flags=CCB_LAST|CCB_LDSIZE|CCB_LDPRS|CCB_LDPPMP|CCB_LDPLUT|CCB_CCBPRE|CCB_YOXY|CCB_BGND|CCB_USEAV
    # PPMPC: P0 = MS_PIN (0x2000) | DF=8 (0x0300) = 0x2300; P1 = MS_PIN (0x2000) | DF=16 (0x0000) = 0x2000
    ccb_flags = 0x47E60420
    ppmpc_16amv = (0x2000 << 16) | 0x2300
    pre0_16c = (0 << 6) | 6  # vcnt=0 (h=1), uncoded=0, bpp=6 (16bpp)
    pre1_16c = 0x00001001    # woffset10=0, tlhpcnt=1 (w=2)
    ccb_chunk = b"CCB " + struct.pack(
        ">19I",
        80, 0, ccb_flags, 0, 0, 0,
        0, 0, 0x00100000, 0, 0, 0x00010000, 0, 0,
        ppmpc_16amv, pre0_16c, pre1_16c, 2, 1
    )
    # Pixel 0: P=0, R_amv=3 (*4/8), G_amv=7 (*8/8), B_amv=1 (*2/8), idx=1
    # Pixel 1: P=1, R_amv=7 (*8/16), G_amv=3 (*4/16), B_amv=7 (*8/16), idx=1
    px0_word = (0 << 15) | (3 << 11) | (7 << 8) | (1 << 5) | 1
    px1_word = (1 << 15) | (7 << 11) | (3 << 8) | (7 << 5) | 1
    pdat_chunk = b"PDAT" + struct.pack(">IHH4x", 16, px0_word, px1_word)
    # PLUT[1] = R=16, G=20, B=24 -> (16<<10)|(20<<5)|24
    plut_c1 = (16 << 10) | (20 << 5) | 24
    plut_chunk = b"PLUT" + struct.pack(">IIHH", 16, 2, 0, plut_c1)
    c_16amv = os.path.join(tmp, "amv16.cel")
    rt_16amv = os.path.join(tmp, "amv16.png")
    with open(c_16amv, "wb") as f:
        f.write(ccb_chunk + pdat_chunk + plut_chunk)
    run(["to-png", c_16amv, "-o", rt_16amv])
    assert read_png_rgba(rt_16amv) == (
        2, 1,
        [
            (u5_to_u8(8), u5_to_u8(20), u5_to_u8(6), 255),
            (u5_to_u8(8), u5_to_u8(5), u5_to_u8(12), 255),
        ],
    )


def test_imag_modes(tmp):
    for mode, (w, h) in [
        ("fixed", (16, 16)),
        ("vdl", (16, 16)),
        ("xvdl", (16, 16)),
        ("z24", (16, 15)),
        ("v480", (320, 480)),
        ("v480-vdl", (320, 480)),
    ]:
        src = os.path.join(tmp, f"im_{mode}.png")
        im = os.path.join(tmp, f"im_{mode}.imag")
        rt = os.path.join(tmp, f"im_{mode}_rt.png")
        px = [((x * 13) & 255, (y * 7) & 255, ((x + y) * 5) & 255, 255) for y in range(h) for x in range(w)]
        write_png(src, w, h, px)
        pal = "modern" if "vdl" in mode else "legacy"
        run(["to-imag", src, "--mode", mode, "--palette", pal, "-o", im])
        run(["info", im])
        run(["to-png", im, "-o", rt])
        rw, rh, rpx = read_png_rgba(rt)
        assert (rw, rh) == (w, h)
        if mode == "z24":
            assert rpx == px


def test_nfs_shpm_and_wwww(tmp):
    # 1-char filename + multi-file distinct object IDs + --transparent
    a_png = os.path.join(tmp, "a.png")
    b_png = os.path.join(tmp, "longname.png")
    a_shpm = os.path.join(tmp, "a.3sh")
    a_rt = os.path.join(tmp, "a_rt.png")
    write_png(a_png, 4, 4, [(255, 0, 255, 255), (u5_to_u8(31), 0, 0, 255)] * 8)
    write_png(b_png, 4, 4, [(0, u5_to_u8(31), 0, 255), (0, 0, u5_to_u8(31), 255)] * 8)
    run(["to-nfs-shpm", "--packed", "true", "--transparent", "magenta", a_png, b_png, "-o", a_shpm])
    with open(a_shpm, "rb") as f:
        shpm_bytes = f.read()
    assert shpm_bytes[16:20] == b"a   " and shpm_bytes[24:28] == b"long", (shpm_bytes[16:20], shpm_bytes[24:28])
    run(["info", a_shpm])
    run(["to-png", a_shpm, "-o", os.path.join(tmp, "sh_out{_index}.png")])
    _, _, rpx = read_png_rgba(os.path.join(tmp, "sh_out_0.png"))
    assert rpx[0][3] == 0 and rpx[1] == (u5_to_u8(31), 0, 0, 255)
    # Also exercise to-bmp and to-jpg under sanitizers
    run(["to-bmp", a_png, "-o", os.path.join(tmp, "a.bmp")])
    run(["to-jpg", a_png, "-o", os.path.join(tmp, "a.jpg")])
    run(["info", os.path.join(tmp, "a.bmp")])
    run(["info", os.path.join(tmp, "a.jpg")])

    # Coded 6bpp unpacked SHPM decode
    coded_shpm = bytearray()
    coded_shpm += b"SHPM" + struct.pack(">II", 0, 1) + b"SPoT"
    coded_shpm += b"cod6" + struct.pack(">I", 24)
    coded_shpm += bytes([0x04, 0x00, 0x00, 0x08]) + struct.pack(">HHII", 4, 1, 0, 0)
    coded_shpm += bytes([0x00, 0x10, 0x40, 0x00, 0, 0, 0, 0])  # 4 x 6bpp indices: 0, 1, 1, 0
    coded_shpm += struct.pack(">H", 0x7C00) + struct.pack(">H", 0x03E0) + (b"\x00\x00" * 30)
    struct.pack_into(">I", coded_shpm, 4, len(coded_shpm))
    csh_path = os.path.join(tmp, "coded6.3sh")
    csh_rt = os.path.join(tmp, "coded6_rt.png")
    with open(csh_path, "wb") as f:
        f.write(coded_shpm)
    run(["to-png", csh_path, "-o", csh_rt])
    _, _, cpx = read_png_rgba(csh_rt)
    assert cpx == [(255, 0, 0, 255), (0, 255, 0, 255), (0, 255, 0, 255), (255, 0, 0, 255)]

    # wwww with trailing/intervening 0 empty slot
    wwww = bytearray(b"wwww" + struct.pack(">IIII", 3, 20, 0, 0) + coded_shpm)
    w_path = os.path.join(tmp, "sparse.Fam")
    with open(w_path, "wb") as f:
        f.write(wwww)
    run(["info", w_path])
    run(["to-png", w_path, "-o", os.path.join(tmp, "w_out{_index}.png")])


def test_malformed_and_exit_codes(tmp):
    tiny = os.path.join(tmp, "tiny.bin")
    with open(tiny, "wb") as f:
        f.write(b"ABC")
    run(["info", tiny], expect_rc=1)
    run(["list-chunks", tiny], expect_rc=1)

    trunc = os.path.join(tmp, "trunc.cel")
    with open(trunc, "wb") as f:
        f.write(b"CCB " + struct.pack(">I", 4096) + b"\x00" * 8)
    run(["list-chunks", trunc], expect_rc=1)
    run(["info", trunc], expect_rc=1)
    run(["dpi", trunc], expect_rc=1)
    run(["to-png", trunc, "-o", os.path.join(tmp, "t.png")], expect_rc=1)

    zero_c = os.path.join(tmp, "zero.cel")
    with open(zero_c, "wb") as f:
        f.write(b"CCB " + struct.pack(">I", 0) + b"\x00" * 8)
    run(["list-chunks", zero_c], expect_rc=1)
    run(["dpi", zero_c], expect_rc=1)

    bad_plut = os.path.join(tmp, "bad_plut.cel")
    with open(bad_plut, "wb") as f:
        f.write(b"PLUT" + struct.pack(">II", 16, 999999) + b"\x00" * 4)
    run(["info", bad_plut], expect_rc=1)

    bad_shpm = os.path.join(tmp, "bad_shpm.3sh")
    with open(bad_shpm, "wb") as f:
        f.write(b"SHPM" + struct.pack(">II", 24, 1) + b"SPoT" + b"test" + struct.pack(">I", 99999))
    run(["info", bad_shpm], expect_rc=1)

    bad_wwww = os.path.join(tmp, "bad_wwww.Fam")
    with open(bad_wwww, "wb") as f:
        f.write(b"wwww" + struct.pack(">II", 1, 999999))
    run(["info", bad_wwww], expect_rc=1)

    # Too many colors for 1bpp coded -> must return exit code 1
    p_many = os.path.join(tmp, "many.png")
    write_png(p_many, 4, 1, [(255, 0, 0, 255), (0, 255, 0, 255), (0, 0, 255, 255), (255, 255, 0, 255)])
    run(["to-cel", "--coded", "true", "--bpp", "1", p_many, "-o", os.path.join(tmp, "fail.cel")], expect_rc=1)


def main():
    with tempfile.TemporaryDirectory(prefix="3it_test_") as tmp:
        test_examples(tmp)
        test_banner_and_lrform(tmp)
        test_cel_optimizations_and_roundtrips(tmp)
        test_imag_modes(tmp)
        test_nfs_shpm_and_wwww(tmp)
        test_malformed_and_exit_codes(tmp)
    print("All 3it regression tests passed.")


if __name__ == "__main__":
    main()
