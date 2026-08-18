"""Derive a 1-bit Inkplate bitmap from Letterboxd's official mono decal PNG.

The library's PNG decoder cannot scale, and only 500px assets are served, so
the mark is rasterised once here rather than fetched and scaled on the device.
Run again if the upstream asset changes.

Emits a PROGMEM array for Adafruit_GFX drawBitmap(): set bits are the dark
badge, clear bits are transparent so the page shows through and forms the
three dots.
"""
import struct
import sys
import zlib

SRC = "lbmark.png"
ASSET_URL = "https://a.ltrbxd.com/logos/letterboxd-decal-dots-pos-mono-500px.png"


def decode_png_rgba(path):
    d = open(path, "rb").read()
    assert d[:8] == b"\x89PNG\r\n\x1a\n"
    w = h = depth = ctype = inter = None
    idat = bytearray()
    i = 8
    while i < len(d):
        ln = struct.unpack(">I", d[i:i + 4])[0]
        tag = d[i + 4:i + 8]
        body = d[i + 8:i + 8 + ln]
        if tag == b"IHDR":
            w, h, depth, ctype, _comp, _filt, inter = struct.unpack(">IIBBBBB", body)
        elif tag == b"IDAT":
            idat += body
        i += 12 + ln

    assert depth == 8 and ctype == 6 and inter == 0, (depth, ctype, inter)
    raw = zlib.decompress(bytes(idat))

    bpp = 4
    stride = w * bpp
    out = bytearray(h * stride)
    prev = bytearray(stride)
    pos = 0
    for y in range(h):
        ft = raw[pos]
        pos += 1
        line = bytearray(raw[pos:pos + stride])
        pos += stride
        if ft == 1:      # Sub
            for x in range(bpp, stride):
                line[x] = (line[x] + line[x - bpp]) & 0xFF
        elif ft == 2:    # Up
            for x in range(stride):
                line[x] = (line[x] + prev[x]) & 0xFF
        elif ft == 3:    # Average
            for x in range(stride):
                a = line[x - bpp] if x >= bpp else 0
                line[x] = (line[x] + ((a + prev[x]) >> 1)) & 0xFF
        elif ft == 4:    # Paeth
            for x in range(stride):
                a = line[x - bpp] if x >= bpp else 0
                b = prev[x]
                c = prev[x - bpp] if x >= bpp else 0
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                pr = a if (pa <= pb and pa <= pc) else (b if pb <= pc else c)
                line[x] = (line[x] + pr) & 0xFF
        elif ft != 0:
            raise ValueError("bad filter %d" % ft)
        out[y * stride:(y + 1) * stride] = line
        prev = line
    return w, h, out


def to_gray_on_white(w, h, rgba):
    """Composite over white and return a luminance plane."""
    g = bytearray(w * h)
    for y in range(h):
        for x in range(w):
            o = (y * w + x) * 4
            r, gg, b, a = rgba[o], rgba[o + 1], rgba[o + 2], rgba[o + 3]
            if a != 255:
                f = a / 255.0
                r = r * f + 255 * (1 - f)
                gg = gg * f + 255 * (1 - f)
                b = b * f + 255 * (1 - f)
            g[y * w + x] = int(0.299 * r + 0.587 * gg + 0.114 * b)
    return g


def box_downscale(w, h, gray, tw, th):
    out = [[0.0] * tw for _ in range(th)]
    for ty in range(th):
        y0, y1 = ty * h // th, max(ty * h // th + 1, (ty + 1) * h // th)
        for tx in range(tw):
            x0, x1 = tx * w // tw, max(tx * w // tw + 1, (tx + 1) * w // tw)
            s = n = 0
            for y in range(y0, y1):
                base = y * w
                for x in range(x0, x1):
                    s += gray[base + x]
                    n += 1
            out[ty][tx] = s / n
    return out


def pack(bits, tw, th, threshold=128):
    byte_w = (tw + 7) // 8
    data = bytearray(byte_w * th)
    for y in range(th):
        for x in range(tw):
            if bits[y][x] < threshold:  # dark -> ink
                data[y * byte_w + (x >> 3)] |= 0x80 >> (x & 7)
    return data, byte_w


def emit(size, data, byte_w, path):
    lines = []
    lines.append("#ifndef LETTERBOXD_MARK_H")
    lines.append("#define LETTERBOXD_MARK_H")
    lines.append("")
    lines.append("#include <Arduino.h>")
    lines.append("")
    lines.append("// Letterboxd \"dots\" decal, rasterised from the official asset:")
    lines.append("//   %s" % ASSET_URL)
    lines.append("//")
    lines.append("// Generated, do not hand-edit. The library's PNG decoder cannot rescale and")
    lines.append("// only 500px variants are served, so the mark is reduced to a 1-bit bitmap")
    lines.append("// here instead of being fetched and scaled on every wake.")
    lines.append("//")
    lines.append("// Set bits are the dark badge. Clear bits are left untouched by drawBitmap(),")
    lines.append("// so the white page shows through and forms the three dots.")
    lines.append("#define LB_MARK_W %d" % size)
    lines.append("#define LB_MARK_H %d" % size)
    lines.append("")
    lines.append("static const uint8_t LB_MARK_BITS[] PROGMEM = {")
    for y in range(size):
        row = data[y * byte_w:(y + 1) * byte_w]
        lines.append("    " + ", ".join("0x%02X" % b for b in row) + ",")
    lines.append("};")
    lines.append("")
    lines.append("#endif // LETTERBOXD_MARK_H")
    open(path, "w", encoding="utf-8").write("\n".join(lines) + "\n")


def ascii_preview(bits, size, threshold=128):
    for y in range(size):
        print("   " + "".join("#" if bits[y][x] < threshold else "." for x in range(size)))


if __name__ == "__main__":
    size = int(sys.argv[1]) if len(sys.argv) > 1 else 32
    out = sys.argv[2] if len(sys.argv) > 2 else "LetterboxdMark.h"

    w, h, rgba = decode_png_rgba(SRC)
    gray = to_gray_on_white(w, h, rgba)
    small = box_downscale(w, h, gray, size, size)
    data, byte_w = pack(small, size, size)
    emit(size, data, byte_w, out)

    ink = sum(bin(b).count("1") for b in data)
    print(f"source {w}x{h} -> {size}x{size}, {len(data)} bytes, {ink} ink pixels")
    print(f"wrote {out}")
    ascii_preview(small, size)
