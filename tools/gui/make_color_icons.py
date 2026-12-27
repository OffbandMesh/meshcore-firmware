#!/usr/bin/env python
"""Turn the Noto Color Emoji PNGs into the GUI's color icons (Epic Look #2623, Look-1b #2672).

    python tools/gui/make_color_icons.py            # regenerate the two files below
    python tools/gui/make_color_icons.py --check    # exit 1 if they are out of date

Reads  tools/gui/noto-emoji/emoji_u<codepoint>.png (128x128 RGBA, from
googlefonts/noto-emoji 2D/png/128, SIL OFL 1.1, see OFL.txt beside them).
Writes src/helpers/gui/GuiIconIds.h   the IconId enum, one entry per icon
       src/helpers/gui/GuiIconData.cpp the pixels, at every size in SIZES

Pixel format: LVGL 8 LV_IMG_CF_TRUE_COLOR_ALPHA at LV_COLOR_DEPTH 16 with
LV_COLOR_16_SWAP 1 (src/helpers/gui/lv_conf.h): per pixel, RGB565 high byte,
low byte, then 8-bit alpha. Plain Python (zlib only), so regenerating needs
no package install; output is deterministic, so --check can run in CI.
"""
import os
import struct
import sys
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SRC_DIR = os.path.join(ROOT, "tools", "gui", "noto-emoji")
OUT_H = os.path.join(ROOT, "src", "helpers", "gui", "GuiIconIds.h")
OUT_CPP = os.path.join(ROOT, "src", "helpers", "gui", "GuiIconData.cpp")

# (enum suffix, codepoint). Order is the enum order; append only.
ICONS = [
    ("Person", 0x1F464),       # 👤 Node, companion
    ("Antenna", 0x1F4E1),      # 📡 Radio, repeater
    ("ChartUp", 0x1F4C8),      # 📈 Radio stats
    ("Thermometer", 0x1F321),  # 🌡 Sensors, sensor node
    ("Floppy", 0x1F4BE),       # 💾 SD card
    ("Shield", 0x1F6E1),       # 🛡 Privacy
    ("People", 0x1F465),       # 👥 Contacts, room
    ("Bell", 0x1F514),         # 🔔 Messages & alerts
    ("Desktop", 0x1F5A5),      # 🖥 Display
    ("Signal", 0x1F4F6),       # 📶 Connectivity
    ("Battery", 0x1F50B),      # 🔋 Power
    ("Bolt", 0x26A1),          # ⚡ Actions
    ("Wrench", 0x1F527),       # 🔧 Debug
    ("TestTube", 0x1F9EA),     # 🧪 Experimental
    ("Clipboard", 0x1F4CB),    # 📋 About device
    ("Speech", 0x1F4AC),       # 💬 Home UNREAD
    ("Pin", 0x1F4CD),          # 📍 Home GPS
]
SIZES = [16, 24]   # IconSmall, IconLarge (GuiIcons.h)


# ------------------------------------------------------------------ PNG
def decode_png(data):
    """8-bit RGBA, non-interlaced PNG -> (w, h, rows of [r,g,b,a,...])."""
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError("not a PNG")
    pos, idat, w = 8, b"", None
    while pos < len(data):
        n, = struct.unpack(">I", data[pos:pos + 4])
        kind, body = data[pos + 4:pos + 8], data[pos + 8:pos + 8 + n]
        pos += 12 + n
        if kind == b"IHDR":
            w, h, depth, ctype, _, _, interlace = struct.unpack(">IIBBBBB", body)
            if (depth, ctype, interlace) != (8, 6, 0):
                raise ValueError(f"need 8-bit RGBA non-interlaced, got depth {depth} type {ctype}")
        elif kind == b"IDAT":
            idat += body
        elif kind == b"IEND":
            break
    if w is None:
        raise ValueError("no IHDR")
    raw, stride, rows, prev = zlib.decompress(idat), w * 4, [], bytearray(w * 4)
    if len(raw) != h * (stride + 1):   # truncated or padded: never slice past it into short rows
        raise ValueError(f"image data is {len(raw)} bytes, expected {h * (stride + 1)}")
    for y in range(h):
        f = raw[y * (stride + 1)]
        line = bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        for i in range(stride):
            a = line[i - 4] if i >= 4 else 0
            b = prev[i]
            c = prev[i - 4] if i >= 4 else 0
            if f == 1:
                line[i] = (line[i] + a) & 0xFF
            elif f == 2:
                line[i] = (line[i] + b) & 0xFF
            elif f == 3:
                line[i] = (line[i] + (a + b) // 2) & 0xFF
            elif f == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                line[i] = (line[i] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 0xFF
            elif f != 0:
                raise ValueError(f"bad filter {f}")
        rows.append(line)
        prev = line
    return w, h, rows


# ------------------------------------------------------------ resampling
def box_weights(src, dst):
    """For each output index, [(input index, weight)] covering its share of
    the input exactly, so a size that doesn't divide evenly still averages."""
    scale, out = src / dst, []
    for o in range(dst):
        lo, hi, ws = o * scale, (o + 1) * scale, []
        i = int(lo)
        while i < hi and i < src:
            cover = min(hi, i + 1) - max(lo, i)
            if cover > 1e-9:
                ws.append((i, cover / scale))
            i += 1
        out.append(ws)
    return out


def resample(w, h, rows, size):
    """Area-average to size x size in premultiplied alpha, so transparent
    pixels' color never bleeds into the edge. Returns [(r,g,b,a)] row-major."""
    pm = [[(r[x * 4] * r[x * 4 + 3], r[x * 4 + 1] * r[x * 4 + 3], r[x * 4 + 2] * r[x * 4 + 3], r[x * 4 + 3])
           for x in range(w)] for r in rows]
    wx, wy = box_weights(w, size), box_weights(h, size)
    horiz = [[tuple(sum(row[i][k] * f for i, f in wx[o]) for k in range(4)) for o in range(size)] for row in pm]
    out = []
    for oy in range(size):
        for ox in range(size):
            r, g, b, a = (sum(horiz[i][ox][k] * f for i, f in wy[oy]) for k in range(4))
            if a < 0.5:
                out.append((0, 0, 0, 0))
            else:
                out.append((min(255, round(r / a)), min(255, round(g / a)), min(255, round(b / a)),
                            min(255, round(a))))
    return out


def pack_rgb565a8_swapped(px):
    """[(r,g,b,a)] -> bytes: RGB565 high byte, low byte, alpha (LV_COLOR_16_SWAP 1)."""
    out = bytearray()
    for r, g, b, a in px:
        c = (round(r * 31 / 255) << 11) | (round(g * 63 / 255) << 5) | round(b * 31 / 255)
        out += bytes((c >> 8, c & 0xFF, a))
    return bytes(out)


# ---------------------------------------------------------------- output
def utf8_escaped(cp):
    return "".join(f"\\x{b:02X}" for b in chr(cp).encode("utf-8"))


def render():
    header = [
        "#pragma once",
        "",
        "// Generated by tools/gui/make_color_icons.py; do not edit. Epic Look (#2623).",
        "// One id per color icon; the pixels are in GuiIconData.cpp.",
        "",
        "#include <stdint.h>",
        "",
        "namespace offband {",
        "namespace gui {",
        "",
        "enum IconId : uint8_t {",
    ]
    for name, cp in ICONS:
        header.append(f"  Icon{name},  // U+{cp:04X}")
    header += ["  IconCount,", "  IconNone = 0xFF", "};", "", "}  // namespace gui", "}  // namespace offband", ""]

    cpp = [
        "// Generated by tools/gui/make_color_icons.py; do not edit. Epic Look (#2623).",
        "// Noto Color Emoji (googlefonts/noto-emoji, 2D/png/128), Copyright 2013 Google LLC,",
        "// SIL Open Font License 1.1: tools/gui/noto-emoji/OFL.txt. Resized for the GUI.",
        "// Per pixel: RGB565 high byte, low byte (LV_COLOR_16_SWAP 1), then 8-bit alpha.",
        "",
        '#include "GuiIcons.h"',
        "",
        "namespace offband {",
        "namespace gui {",
        "",
        "namespace {",
        "",
    ]
    table = []
    for name, cp in ICONS:
        with open(os.path.join(SRC_DIR, f"emoji_u{cp:x}.png"), "rb") as f:
            w, h, rows = decode_png(f.read())
        entry = []
        for size in SIZES:
            data = pack_rgb565a8_swapped(resample(w, h, rows, size))
            var = f"k{name}{size}"
            cpp.append(f"const uint8_t {var}[] = {{")
            for i in range(0, len(data), 24):
                cpp.append("  " + ", ".join(f"0x{b:02X}" for b in data[i:i + 24]) + ",")
            cpp += ["};", ""]
            entry.append(f"{{{size}, {size}, {var}}}")
        table.append(f"  {{{', '.join(entry)}}},  // Icon{name}")
    cpp += ["}  // namespace", "",
            "const IconBitmap kIconBitmaps[IconCount][IconSizeCount] = {"] + table + ["};", ""]
    cpp.append("const char* const kIconGlyphUtf8[IconCount] = {")
    for name, cp in ICONS:
        cpp.append(f'  "{utf8_escaped(cp)}",  // Icon{name}')
    cpp += ["};", "", "}  // namespace gui", "}  // namespace offband", ""]
    return "\n".join(header), "\n".join(cpp)


def main(argv):
    h, cpp = render()
    if "--check" in argv:
        # Default newline handling reads CRLF as LF, so a Windows checkout
        # (core.autocrlf) compares equal to the LF text written here.
        stale = [p for p, text in ((OUT_H, h), (OUT_CPP, cpp))
                 if not os.path.exists(p) or open(p, encoding="utf-8").read() != text]
        for p in stale:
            print(f"out of date: {os.path.relpath(p, ROOT)} (run tools/gui/make_color_icons.py)")
        return 1 if stale else 0
    for p, text in ((OUT_H, h), (OUT_CPP, cpp)):
        with open(p, "w", encoding="utf-8", newline="\n") as f:
            f.write(text)
        print(f"wrote {os.path.relpath(p, ROOT)} ({len(text)} chars)")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
