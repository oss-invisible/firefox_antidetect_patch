"""One table from the files of the two builds: per event type, the median of the medians and of the p90s, and the difference."""
import glob
import json
import statistics
import sys

TYPES = ["mousemove", "pointerdown", "mousedown", "mouseup", "click"]


def turns(label):
    return [turn for name in sorted(glob.glob("out/%s-*.json" % label)) for turn in json.load(open(name, encoding="utf-8"))]


def middle(rows, kind, key):
    return statistics.median(row[kind][key] for row in rows)


before, after = turns("before"), turns("after")
print("turns before=%d after=%d" % (len(before), len(after)))
if not before or not after:
    sys.exit("one of the two builds has no turn")
print("| event | median before | median after | delta ms | p90 before | p90 after | delta ms |")
print("|---|---|---|---|---|---|---|")
for kind in TYPES:
    a, b = middle(before, kind, "median_ms"), middle(after, kind, "median_ms")
    c, d = middle(before, kind, "p90_ms"), middle(after, kind, "p90_ms")
    print("| %s | %.3f | %.3f | %+.3f | %.3f | %.3f | %+.3f |" % (kind, a, b, b - a, c, d, d - c))
    spread = [row[kind]["median_ms"] for row in before], [row[kind]["median_ms"] for row in after]
    print("    medians of each turn: before %s after %s" % (spread[0], spread[1]))
