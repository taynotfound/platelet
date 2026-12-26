#!/usr/bin/env python3
"""Draws the graphs and tables from one results file. Run it after `run.py`, or on its own:

    python3 bench/graphs.py [docs/benchmarks/results.json]

It writes a light and a dark SVG for every figure into docs/benchmarks, replaces what stands between the
two benchmark markers in README.md, and prints all tables. A figure without a measurement is drawn as a
hatched, empty bar that says so, and reads "–" in the tables. Nothing is ever filled in by hand.
"""
import json
import os
import statistics
import sys
from xml.sax.saxutils import escape

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "docs", "benchmarks")
WAITING = "waiting for the first CI run"
START, END = "<!-- benchmarks:start -->", "<!-- benchmarks:end -->"

NAMES = {
    "platelet": "Platelet",
    "platelet-awake": "Platelet, tabs never sleep",
    "platelet-full": "Platelet, full engine only",
    "platelet-full-awake": "Platelet, full engine, no sleep",
    "platelet-light": "Platelet, light pages left light",
    "firefox": "Firefox",
    "zen": "Zen",
    "chromium": "Chromium",
}
ALL = [n for n in NAMES if n != "platelet-light"]
PRODUCTS = ["platelet", "firefox", "zen", "chromium"]
SPEED = ["platelet", "platelet-light", "firefox", "zen", "chromium"]

# file name, group, metric, title, unit, which way is better, rows
FIGURES = [
    ("memory-5-tabs-idle", "local", "memory_5_tabs_idle_mb", "Memory, five tabs, a minute after loading", "MB", "lower", ALL),
    ("memory-5-tabs-loaded", "local", "memory_5_tabs_loaded_mb", "Memory, five tabs, just loaded", "MB", "lower", ALL),
    ("memory-1-tab-idle", "local", "memory_1_tab_idle_mb", "Memory, one tab, a minute after loading", "MB", "lower", ALL),
    ("memory-1-tab-loaded", "local", "memory_1_tab_loaded_mb", "Memory, one tab, just loaded", "MB", "lower", ALL),
    ("first-window", "local", "first_window_ms", "Time until the first window shows", "ms", "lower", ALL),
    ("page-title", "local", "page_title_ms", "Start until the page's title is in the window", "ms", "lower", ALL),
    ("speedometer", "local", "speedometer", "Speedometer 3", "score", "higher", SPEED),
    ("package-size", "sizes", "package_mb", "Size of the download", "MB", "lower", PRODUCTS),
    ("unpacked-size", "sizes", "unpacked_mb", "Size once unpacked", "MB", "lower", PRODUCTS),
    ("live-memory-5-tabs-idle", "live", "memory_5_tabs_idle_mb", "Live sites (they change daily): memory, five tabs, after a minute", "MB", "lower",
     ["platelet", "platelet-awake", "firefox", "zen", "chromium"]),
]
IN_README = ["memory-5-tabs-idle", "memory-1-tab-idle", "first-window", "package-size"]

THEMES = {
    "light": {"ink": "#0b0b0b", "soft": "#52514e", "axis": "#c3c2b7", "ours": "#2a78d6", "theirs": "#898781"},
    "dark": {"ink": "#ffffff", "soft": "#c3c2b7", "axis": "#4a4a46", "ours": "#3987e5", "theirs": "#898781"},
}


def values(data, group, metric, variant):
    if group == "sizes":
        v = data.get("sizes", {}).get(metric, {}).get(variant)
        return [] if v is None else [v]
    return data.get("metrics", {}).get(group, {}).get(metric, {}).get(variant, [])


def number(v):
    return f"{v:,.0f}" if abs(v) >= 100 else f"{v:.1f}".rstrip("0").rstrip(".")


def summary(vs):
    if not vs:
        return "–"
    mid = number(statistics.median(vs))
    return mid if len(vs) == 1 else f"{mid} ({number(min(vs))}–{number(max(vs))})"


def svg(data, group, metric, title, unit, better, rows, theme):
    c = THEMES[theme]
    width, left, right, row, top = 760, 230, 150, 30, 52
    height = top + row * len(rows) + 8
    found = {r: values(data, group, metric, r) for r in rows}
    biggest = max((max(v) for v in found.values() if v), default=0)
    span = width - left - right
    out = [
        f'<svg xmlns="http://www.w3.org/2000/svg" width="{width}" height="{height}" viewBox="0 0 {width} {height}" '
        f'role="img" aria-label="{escape(title)}" font-family="system-ui, -apple-system, Segoe UI, sans-serif">',
        f'<defs><pattern id="h" width="7" height="7" patternUnits="userSpaceOnUse" patternTransform="rotate(45)">'
        f'<line x1="0" y1="0" x2="0" y2="7" stroke="{c["theirs"]}" stroke-width="2"/></pattern></defs>',
        f'<text x="0" y="17" font-size="15" font-weight="600" fill="{c["ink"]}">{escape(title)}</text>',
        f'<text x="0" y="36" font-size="12" fill="{c["soft"]}">{unit}, {better} is better'
        f'{"" if biggest else " · placeholder, no measurement yet"}</text>',
    ]
    for i, variant in enumerate(rows):
        y = top + i * row
        vs = found[variant]
        ours = variant.startswith("platelet")
        bold = ' font-weight="600"' if ours else ""
        out.append(f'<text x="{left - 10}" y="{y + 15}" font-size="12.5" text-anchor="end" fill="{c["ink"]}"'
                   f'{bold}>{escape(NAMES[variant])}</text>')
        if vs:
            mid = statistics.median(vs)
            w = max(span * mid / biggest, 4)
            colour = c["ours"] if ours else c["theirs"]
            out.append(f'<path d="M{left},{y + 3}h{w - 4:.1f}a4,4 0 0 1 4,4v8a4,4 0 0 1 -4,4h-{w - 4:.1f}z" fill="{colour}">'
                       f'<title>{escape(NAMES[variant])}: {summary(vs)} {unit}</title></path>')
            end = w
            if len(vs) > 1:
                lo, hi = span * min(vs) / biggest, span * max(vs) / biggest
                out.append(f'<path d="M{left + lo:.1f},{y + 11}H{left + hi:.1f}M{left + lo:.1f},{y + 7}v8M{left + hi:.1f},{y + 7}v8" '
                           f'stroke="{c["ink"]}" stroke-width="1" fill="none"/>')
                end = max(w, hi)
            out.append(f'<text x="{left + end + 8:.1f}" y="{y + 15}" font-size="12" fill="{c["soft"]}">{summary(vs)}</text>')
        else:
            out.append(f'<rect x="{left}" y="{y + 3}" width="{span}" height="16" rx="4" fill="url(#h)" fill-opacity="0.45" '
                       f'stroke="{c["theirs"]}" stroke-dasharray="4 3"/>')
            out.append(f'<text x="{left + span / 2}" y="{y + 15}" font-size="12" text-anchor="middle" fill="{c["ink"]}">'
                       f'{WAITING if data.get("status") != "measured" else "not measured"}</text>')
    out.append(f'<path d="M{left},{top}v{row * len(rows) - 6}" stroke="{c["axis"]}" stroke-width="1"/>')
    out.append("</svg>")
    return "\n".join(out) + "\n"


def picture(name, title, prefix):
    return (f'<picture>\n  <source media="(prefers-color-scheme: dark)" srcset="{prefix}{name}-dark.svg">\n'
            f'  <img alt="{escape(title)}" src="{prefix}{name}-light.svg" width="760">\n</picture>\n')


def where(data):
    m, v = data.get("machine", {}), data.get("versions", {})
    versions = ", ".join(f"{NAMES.get(k, k)} {x}" for k, x in v.items() if x)
    others = data.get("others")
    if others:
        versions += (f". The figures of the other browsers are from an earlier run on the same laptop, on {others['date']} "
                     f"beside commit `{others['commit'][:12]}`")
    return (f"Measured {data.get('date')} on {data.get('where')}, commit `{str(data.get('commit'))[:12]}`, "
            f"{data.get('method', {}).get('rounds')} rounds: {m.get('cpu')}, {m.get('cores')} cores, {m.get('memory_gb')} GB, "
            f"{m.get('system')}, {m.get('display')}. {versions}. Bars are medians, lines and brackets the lowest and highest run.\n")


def table(data, group, rows, columns):
    head = "| | " + " | ".join(t for t, _ in columns) + " |\n|---|" + "---:|" * len(columns) + "\n"
    body = "".join(
        f"| {NAMES[r]} | " + " | ".join(summary(values(data, group, m, r)) for _, m in columns) + " |\n" for r in rows)
    return head + body


METHOD = """`bench/run.py` does it, on a laptop. Firefox, Zen and Chromium were measured with
a YouTube video playing in another browser all the while, and Platelet later the same day without one. That makes their times
and scores look worse beside Platelet's than they are; memory hardly depends on it. Every run has a fresh
profile, and the order of the browsers changes from round to round. The test pages are five local ones written by
`bench/pages.py`, each on a loopback address of its own so that every tab is a site of its own.

- Memory is PSS summed over the whole process tree, so that shared memory is counted once. Hemoglobin seals
  the processes of its pages, and nobody may read how their memory is shared, so they count in full (RSS).
- Platelet puts background tabs to sleep after about 30 seconds, and their pages leave memory. That is part of
  the result, so the figures are given with sleep and without. Firefox, Zen and Chromium run as they come.
- "Full engine only" makes Platelet use WebKitGTK for the test pages; otherwise it picks for itself, and
  these pages go to Hemoglobin.
- It ran on a KDE desktop of its own that is not shown on the screen, drawn by the laptop's NVIDIA GeForce
  940MX, the same for all browsers. The driver's part in memory differs from card to card.
- Speedometer 3.1 runs from a copy on the laptop, in a run of its own after the other figures. In Platelet it opens in
  Hemoglobin. Platelet shows light pages dark unless you turn that off, which costs speed on pages that change
  all the time, so its score is given with and without. Chromium runs without its
  sandbox, which Ubuntu refuses to this build.
- The page's title in the window is not the same as the page being drawn completely.
- The downloads are not alike: Platelet's AppImage carries WebKitGTK with it and leaves out the engine for
  calls (124 MB, fetched when first wanted); Firefox, Zen and Chromium use more libraries of the system.
- The Chromium here is Google's "Chrome for Testing" build.
"""


def main():
    source = sys.argv[1] if len(sys.argv) > 1 else os.path.join(OUT, "results.json")
    with open(source) as f:
        data = json.load(f)
    os.makedirs(OUT, exist_ok=True)
    for name, group, metric, title, unit, better, rows in measured(data) if data.get("status") == "measured" else []:
        for theme in THEMES:
            with open(os.path.join(OUT, f"{name}-{theme}.svg"), "w", encoding="utf-8", newline="\n") as f:
                f.write(svg(data, group, metric, title, unit, better, rows, theme))

    write_readme(data)
    print(tables(data))


def tables(data):
    """Every figure as text. The README folds it away."""
    memory = [("1 tab, loaded", "memory_1_tab_loaded_mb"), ("1 tab, 1 min", "memory_1_tab_idle_mb"),
              ("5 tabs, loaded", "memory_5_tabs_loaded_mb"), ("5 tabs, 1 min", "memory_5_tabs_idle_mb")]
    text = [where(data),
            "**Memory (MB)**\n", table(data, "local", ALL, memory),
            "**Time (ms)**\n", table(data, "local", ALL, [("First window", "first_window_ms"), ("Page title", "page_title_ms")])]
    shown = {f[0] for f in measured(data)}
    if shown & {"package-size", "unpacked-size"}:
        text += ["**Size (MB)**\n", table(data, "sizes", PRODUCTS, [("Download", "package_mb"), ("Unpacked", "unpacked_mb")])]
    if "speedometer" in shown:
        text += ["**Speedometer 3**\n", table(data, "local", SPEED, [("Score", "speedometer")])]
    if "live-memory-5-tabs-idle" in shown:
        text += ["**Live sites (MB)**\n",
                 "A group of its own: these sites change from day to day, and their figures cannot be repeated.\n",
                 table(data, "live", ["platelet", "platelet-awake", "firefox", "zen", "chromium"],
                       [("5 tabs, loaded", "memory_5_tabs_loaded_mb"), ("5 tabs, 1 min", "memory_5_tabs_idle_mb")])]
    if data.get("failures"):
        text.append("**Runs that failed**\n")
        text.append("".join(f"- {NAMES.get(x['variant'], x['variant'])}: {x['what']}\n" for x in data["failures"]))
    return "\n".join(text)


def folded(title, body):
    return f"<details>\n<summary>{title}</summary>\n\n{body}\n</details>\n"


def measured(data):
    """The figures there are numbers for. The others are left out."""
    return [f for f in FIGURES if any(values(data, f[1], f[2], variant) for variant in f[6])]


def write_readme(data):
    readme = os.path.join(ROOT, "README.md")
    with open(readme, encoding="utf-8") as f:
        whole = f.read()
    if whole.count(START) != 1 or whole.count(END) != 1 or whole.index(START) > whole.index(END):
        sys.exit(f"README.md needs {START} and {END}, once each and in this order.")
    before, after = whole.split(START)[0], whole.split(END)[1]
    if data.get("status") != "measured":
        # A row of empty graphs says less than one line.
        with open(readme, "w", encoding="utf-8", newline="\n") as f:
            f.write(before + START + "\nNo results yet.\n" + END + after)
        return
    block = [where(data)]
    block += [picture(n, t, "docs/benchmarks/") for n, _, _, t, *_ in measured(data) if n in IN_README]
    block.append(folded("The other graphs", "\n".join(
        picture(n, t, "docs/benchmarks/") for n, _, _, t, *_ in measured(data) if n not in IN_README)))
    block.append(folded("Every figure as a table", tables(data)))
    block.append(folded("How it is measured", METHOD))
    with open(readme, "w", encoding="utf-8", newline="\n") as f:
        f.write(before + START + "\n" + "\n".join(block) + END + after)


if __name__ == "__main__":
    main()
