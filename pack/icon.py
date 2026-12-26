#!/usr/bin/env python3
"""Writes the picture that a window hands to the desktop: icon.py > pkg/ui/linux/app_icon.h  Needs ImageMagick."""
import os, subprocess, struct

SIZE = 64
here = os.path.dirname(os.path.abspath(__file__))
# ImageMagick's own reader stumbles over a path without spaces.
svg = open(f"{here}/platelet.svg").read().replace("M128 82C112 106 102 122 102 140a26 26 0 0 0 52 0c0-18-10-34-26-58z", "M 128 82 C 112 106 102 122 102 140 C 102 154.4 113.6 166 128 166 C 142.4 166 154 154.4 154 140 C 154 122 144 106 128 82 Z")
raw = subprocess.run(["magick", "-background", "none", "-density", "300", "svg:-", "-resize", f"{SIZE}x{SIZE}", "-depth", "8", "rgba:-"], input=svg.encode(), capture_output=True, check=True).stdout
assert len(raw) == SIZE * SIZE * 4
dots = ["0x%08x" % (a << 24 | r << 16 | g << 8 | b) for r, g, b, a in struct.iter_unpack("4B", raw)]
print("// Platelet's logo, made by pack/icon.py from pack/platelet.svg: ARGB, not premultiplied.\n#pragma once\n#include <stdint.h>")
print(f"#define APP_ICON_SIZE {SIZE}\nstatic const uint32_t app_icon[APP_ICON_SIZE * APP_ICON_SIZE] = {{")
for i in range(0, len(dots), 12):
    print("    " + ", ".join(dots[i:i + 12]) + ",")
print("};")
