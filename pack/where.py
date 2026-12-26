#!/usr/bin/env python3
"""where.py SYMBOLS_FOLDER < REPORT: puts function names behind the places in a crash report.

SYMBOLS_FOLDER is the unpacked symbols.tar.xz of the same release. Places in libraries that are not ours stay as they
are: `debuginfod-find debuginfo ID` fetches the symbols of Ubuntu's libraries by the id at the end of the line."""
import bisect
import os
import re
import sys

tables = {}


def table(name):
    if name not in tables:
        path = os.path.join(sys.argv[1], os.path.basename(name) + ".txt")
        rows = []
        if os.path.exists(path):
            with open(path, encoding="utf-8", errors="replace") as f:
                for line in f:
                    parts = line.split(None, 2)
                    if len(parts) == 3 and parts[1] in "tTwW":
                        rows.append((int(parts[0], 16), parts[2].strip()))
        tables[name] = rows
    return tables[name]


for line in sys.stdin:
    line = line.rstrip("\n")
    m = re.match(r"at ([\w.+-]+)\+0x([0-9a-f]+)", line)
    rows = table(m[1]) if m else []
    if rows:
        at = int(m[2], 16)
        i = bisect.bisect_right(rows, (at, "\uffff")) - 1
        if i >= 0:
            line += f"  {rows[i][1]}+{at - rows[i][0]:#x}"
    print(line)
