#!/usr/bin/env python3
"""Points a copy of libwebkit2gtk at helper programs relative to the working directory.

WebKit starts its page, network and GPU processes from a path fixed at build time. Swapping
`/usr` for `././` (same length) makes that path relative, so a bundle works from any folder.
libenchant looks for the modules that read dictionaries in the same fixed way: run this on it too.
"""
import sys

path = sys.argv[1]
with open(path, "rb") as f:
    data = f.read()
old = b"/usr/lib/x86_64-linux-gnu/" + (b"enchant-2" if "enchant" in path else b"webkit2gtk-4.1")
new = b"././" + old[4:]
count = data.count(old)
if count == 0 and data.count(new) == 0:
    sys.exit(f"{path}: no helper path found")
with open(path, "wb") as f:
    f.write(data.replace(old, new))
print(f"relocated {count} paths")
