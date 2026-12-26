#!/usr/bin/env python3
"""Puts new figures of Platelet beside the ones that the other browsers already have.

    python3 bench/merge.py NEW.json [docs/benchmarks/results.json]

The others keep their figures and the date of them, which the report then names. Only sensible on the same machine.
"""
import json
import sys

new = json.load(open(sys.argv[1]))
path = sys.argv[2] if len(sys.argv) > 2 else "docs/benchmarks/results.json"
old = json.load(open(path))
if new["machine"]["cpu"] != old["machine"]["cpu"]:
    sys.exit("Another machine: measure all of them again.")
old["others"] = old.get("others") or {"date": old["date"], "commit": old["commit"]}
for group, metrics in new["metrics"].items():
    for metric, by in metrics.items():
        for name, values in by.items():
            if name.startswith("platelet"):
                old["metrics"].setdefault(group, {}).setdefault(metric, {})[name] = values
old["date"], old["commit"] = new["date"], new["commit"]
old["versions"]["platelet"] = new["versions"]["platelet"]
json.dump(old, open(path, "w"), indent=1)
