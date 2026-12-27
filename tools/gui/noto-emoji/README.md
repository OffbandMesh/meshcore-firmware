# Noto Color Emoji, source artwork for the GUI's color icons

The 17 PNGs here are from Google's **Noto Color Emoji**, [googlefonts/noto-emoji](https://github.com/googlefonts/noto-emoji), folder `2D/png/128/`. They were fetched unmodified on 2026-12-26, at upstream commit `99701e07d3d1fe1bdbcdb14964547f0fd592966f`. Each one is 128×128, 8-bit RGBA.

**License:** SIL Open Font License 1.1, Copyright 2013 Google LLC. See [`OFL.txt`](OFL.txt), which is upstream's `LICENSE` file, copied as-is. Upstream moved that file from Apache 2.0 to OFL 1.1 on 2024-07-29 (commit `254596e5`). Upstream's README still says the images are Apache 2.0, but the license file is the one that applies. It's the same license as the one-color Noto Emoji in `src/helpers/gui/fonts/` (#1501).

What OFL means here:
- The icons ship inside the firmware with this license and credit.
- The resized versions stay under OFL.
- They are never sold on their own.

**How they're used:** `tools/gui/make_color_icons.py` turns each PNG into 16 px and 24 px LVGL pixels, written to `src/helpers/gui/GuiIconIds.h` and `src/helpers/gui/GuiIconData.cpp`. Edit the PNG list there, never the generated files. CI runs `scripts/test_make_color_icons.py`, which fails if those files drift from what the script generates. Epic Look, #2623; task #2672.

Only the screens' own icons are in color. Emoji inside messages are still drawn from the one-color font.
