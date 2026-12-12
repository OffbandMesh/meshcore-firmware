#!/usr/bin/env python3
"""Fail if any colour swatch in the generated report resolves to nothing.

This exists because a swatch that references an undefined class, or one styled
with an SVG-only property, renders as an invisible blank and the page still
looks plausible -- the chart is coloured, so nothing obviously breaks. That bug
shipped twice: first `.s1f {fill:...}` applied to an HTML <i> (fill does not
affect HTML), then class names updated without the matching CSS being emitted.
"""
from __future__ import annotations

import pathlib
import re
import sys

HTML = pathlib.Path(__file__).resolve().parent.parent / "docs" / "rf-fleet-report.html"


def main() -> int:
    s = HTML.read_text(encoding="utf-8")
    problems: list[str] = []

    # Classes that give an HTML element a visible colour block.
    defined = set(re.findall(r"\.(k\d+)\s*\{\s*background:", s))

    # Deliberate no-colour placeholders. These must still RESOLVE to something
    # visible (a border), or a pending row's swatch becomes an invisible gap
    # that shifts its label -- the phantom-indent bug in a different form.
    # `kaug` is the dashed-line key for a reference curve: no fill, a dashed top
    # border in a theme token. `background:none` paints nothing and neither does
    # `border:none` or `border:0`, so only a real background or a border with a
    # width, on any side, counts as visible.
    flat = s.replace(" ", "")
    for name in ("bandkey", "blank", "kaug"):
        if f".key.{name}{{" in flat:
            rule = flat.split(f".key.{name}{{", 1)[1].split("}", 1)[0]
            if (re.search(r"background:(?!none|transparent)", rule)
                    or re.search(r"border(-top|-right|-bottom|-left)?:(?!none|0(?![.\d]))",
                                 rule)):
                defined.add(name)

    used: set[str] = set()
    # Backreference on the quote char, so a class built by string concatenation
    # (`class="key k'+(i+1)+'"`) is not mis-read as a literal class named "k".
    for _q, m in re.findall(r"""class=(['"])key ([a-z0-9]+)\1""", s):
        used.add(m)
    # ...that concatenated form is the tooltip; resolve it to the slots it builds.
    if re.search(r"""class="key k'\s*\+\s*\(i\s*\+\s*1\)""", s):
        used.update(defined - {"bandkey"})

    missing = sorted(used - defined)
    if missing:
        problems.append(f"swatch classes used but never defined: {missing}")

    svg_only = re.findall(r"""class=['"]key s\d+f['"]""", s)
    if svg_only:
        problems.append(
            f"{len(svg_only)} HTML swatch(es) styled with an SVG-only `fill` class")

    # Every categorical class must also have a dark-mode rule, or the dark page
    # silently renders the light palette. Placeholders are exempt: they are
    # styled from theme tokens, which already swap.
    placeholders = {"bandkey", "blank", "kaug"}
    for k in sorted(defined - placeholders):
        if not re.search(rf"\]\s*\.{k}\s*\{{\s*background:", s):
            problems.append(f".{k} has no dark-mode background rule")

    # Any colour defined only inside a media/theme block never applies in the
    # un-stamped default state.
    root = re.search(r":root \{(.*?)\n\}", s, re.S)
    if root:
        tokens = set(re.findall(r"(--[a-z0-9-]+):", root.group(1)))
        used_tokens = set(re.findall(r"var\((--[a-z0-9-]+)\)", s))
        orphan = sorted(used_tokens - tokens)
        if orphan:
            problems.append(f"tokens used but not defined on bare :root: {orphan}")

        # ...and a token the light palette defines but neither dark scope
        # redefines renders the light colour on a dark ground. Both scopes must
        # carry it: the media query for OS-dark, the stamp for the toggle.
        for scope, pat in ((":root:not([data-theme=\"light\"])",
                            r':root:not\(\[data-theme="light"\]\) \{(.*?)\n  \}'),
                           (':root[data-theme="dark"]',
                            r':root\[data-theme="dark"\] \{(.*?)\n\}')):
            m = re.search(pat, s, re.S)
            if not m:
                problems.append(f"no {scope} token block found")
                continue
            dark = set(re.findall(r"(--[a-z0-9-]+):", m.group(1)))
            missing = sorted((tokens & used_tokens) - dark)
            if missing:
                problems.append(f"{scope} does not redefine: {missing}")

    if problems:
        print("FAIL")
        for p in problems:
            print("  -", p)
        return 1
    print(f"OK  {len(defined)} swatch classes, all defined, all dark-paired")
    return 0


if __name__ == "__main__":
    sys.exit(main())
