#!/usr/bin/env python3
"""Subset a full MaterialSymbols.ttf down to only the codepoints referenced in
gerber_viewer/assets/matsym_codepoints_utf8.h.

Usage:
    python tools/subset_icons.py path/to/MaterialSymbols.ttf
"""

import os
import re
import sys
from pathlib import Path
from fontTools.subset import Options, Subsetter
from fontTools.ttLib import TTFont


def main() -> int:
    if len(sys.argv) < 2:
        print("Usage: python tools/subset_icons.py <path-to-full-MaterialSymbols.ttf>")
        return 1

    repo_root = Path(__file__).resolve().parent.parent
    header_path = repo_root / "gerber_viewer" / "assets" / "matsym_codepoints_utf8.h"
    out_path = repo_root / "gerber_viewer" / "assets" / "MaterialSymbolsSubset.ttf"

    text = header_path.read_text(encoding="utf-8")
    codepoints = sorted({int(m, 16) for m in re.findall(r"U\+([0-9A-Fa-f]{4,6})", text)})
    if not codepoints:
        print(f"No U+XXXX codepoints found in {header_path}")
        return 1

    font = TTFont(sys.argv[1])
    opts = Options()
    opts.layout_features = []
    opts.hinting = False
    opts.desubroutinize = True
    opts.drop_tables += ["GPOS", "GSUB", "GDEF"]
    subsetter = Subsetter(options=opts)
    subsetter.populate(unicodes=codepoints)
    subsetter.subset(font)
    font.save(str(out_path))

    check = TTFont(str(out_path))
    cmap = check.getBestCmap()
    missing = [f"U+{cp:04X}" for cp in codepoints if cp not in cmap]
    print(f"Wrote {out_path} ({os.path.getsize(out_path)} bytes, {len(cmap)} glyphs, missing={missing})")
    return 1 if missing else 0


if __name__ == "__main__":
    raise SystemExit(main())
