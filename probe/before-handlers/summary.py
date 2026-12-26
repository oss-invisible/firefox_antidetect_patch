"""One table from the files of the four builds: per event type, the median of the medians of the turns, and the difference from porto.

A difference counts when it is over 5% of porto's median or over the 0.1 ms ceiling; both are printed.
"""
import collections
import glob
import json
import statistics

BUILDS = ["porto", "unione", "a", "c"]
TYPES = ["mousemove", "pointerdown", "mousedown", "mouseup", "click"]


def turns(label):
    return [turn for name in sorted(glob.glob("out/%s-*.json" % label)) for turn in json.load(open(name, encoding="utf-8"))]


def main():
    rows = {label: turns(label) for label in BUILDS}
    print("turns " + " ".join("%s=%d" % (label, len(rows[label])) for label in BUILDS))
    if not all(rows.values()):
        raise SystemExit("a build has no turn")
    for key in ("median_ms", "p90_ms"):
        print("\n### %s per turn, median over the turns (difference from porto)\n" % key)
        print("| event | porto | unione | a | c |")
        print("|---|---|---|---|---|")
        for kind in TYPES:
            values = {label: statistics.median(row[kind][key] for row in rows[label]) for label in BUILDS}
            base = values["porto"]
            cells = ["%.3f" % base]
            for label in BUILDS[1:]:
                delta = values[label] - base
                marks = ("5%" if delta > base * 0.05 else "") + (" 0.1ms" if delta > 0.1 else "")
                cells.append("%.3f (%+.3f%s)" % (values[label], delta, " OVER " + marks.strip() if marks else ""))
            print("| %s | %s |" % (kind, " | ".join(cells)))
    print("\n### a button that takes its icon away, clicked once per turn (what each said, and in how many turns)\n")
    for label in BUILDS:
        for kind in ("pointerdown", "mousedown"):
            said = collections.Counter(row["check"][kind] for row in rows[label])
            print("    %s %s %s" % (label, kind, dict(said)))
    print("\n### medians of each turn\n")
    for kind in TYPES:
        for label in BUILDS:
            print("    %s %s %s" % (kind, label, [row[kind]["median_ms"] for row in rows[label]]))


if __name__ == "__main__":
    main()
