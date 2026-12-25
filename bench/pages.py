#!/usr/bin/env python3
"""Writes the five test pages into bench/pages. They are made, not copied, so that every run loads
exactly the same bytes and nothing belongs to anybody else."""
import os

HERE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "pages")
WORDS = "a platelet is a small cell that helps blood to clot when a vessel is hurt".split()


def words(seed, n):
    return " ".join(WORDS[(seed * 7 + i * 5 + i // 3) % len(WORDS)] for i in range(n))


def page(title, body, head=""):
    return (f"<!DOCTYPE html>\n<html lang=\"en\"><head><meta charset=\"utf-8\"><title>{title}</title>"
            f"{head}</head>\n<body><h1>{title}</h1>\n{body}\n</body></html>\n")


article = "".join(f"<h2>Part {i}</h2><p>{words(i, 120)}. <a href=\"#p{i}\">More</a></p>" for i in range(1, 41))
table = "<table>" + "".join(
    "<tr>" + "".join(f"<td>{(r * 31 + c * 17) % 997}</td>" for c in range(8)) + "</tr>" for r in range(400)
) + "</table>"
form = "<form>" + "".join(
    f"<p><label>Field {i} <input name=\"f{i}\"></label> <select><option>{words(i, 2)}</option></select></p>"
    for i in range(120)
) + "</form>"
app = """<div id="list"></div><canvas id="c" width="600" height="300"></canvas>
<script>
const list = document.getElementById("list");
for (let i = 0; i < 2000; i++) {
  const row = document.createElement("div");
  row.textContent = "Row " + i + ": " + (i * i % 1009);
  list.appendChild(row);
}
const g = document.getElementById("c").getContext("2d");
for (let i = 0; i < 600; i++) { g.fillStyle = "hsl(" + i % 360 + ",60%,50%)"; g.fillRect(i, 0, 1, 300); }
</script>"""
gallery = "".join(
    f"<figure><svg width=\"320\" height=\"180\" viewBox=\"0 0 32 18\">"
    + "".join(f"<rect x=\"{x}\" y=\"{y}\" width=\"1\" height=\"1\" fill=\"hsl({(x * 11 + y * 29 + i * 47) % 360},60%,55%)\"/>"
              for y in range(0, 18, 2) for x in range(0, 32, 2))
    + f"</svg><figcaption>{words(i, 12)}</figcaption></figure>" for i in range(24)
)

os.makedirs(HERE, exist_ok=True)
for name, title, body in [("article", "Bench article", article), ("table", "Bench table", table),
                          ("form", "Bench form", form), ("app", "Bench app", app),
                          ("gallery", "Bench gallery", gallery)]:
    with open(os.path.join(HERE, name + ".html"), "w", encoding="utf-8", newline="\n") as f:
        f.write(page(title, body))
