"""Two tables from the files of the builds: per reading, the median of the medians of the turns, and the difference from porto.
The first has the builds with the client's own press, the second those builds with each press held 300 ms.

A difference counts when it is over 5% of porto's median or over the 0.1 ms ceiling; both are printed.
"""
import collections
import glob
import json
import statistics

GROUPS = [["porto", "c", "h", "i"], ["portou300", "c300", "h300", "i300"]]
TYPES = ["mousemove", "pointerdown", "mousedown", "mouseup", "click", "held", "down_to_up"]


def turns(label):
    return [turn for name in sorted(glob.glob("out/%s-*.json" % label)) for turn in json.load(open(name, encoding="utf-8"))]


def table(builds):
    rows = {label: turns(label) for label in builds}
    print("\nturns " + " ".join("%s=%d" % (label, len(rows[label])) for label in builds))
    if not rows[builds[0]]:
        raise SystemExit("%s has no turn: there is nothing to compare with" % builds[0])
    builds = [label for label in builds if rows[label]]
    types = [kind for kind in TYPES if all(kind in row for label in builds for row in rows[label])]
    for key in ("median_ms", "p90_ms"):
        print("\n### %s per turn, median over the turns (difference from %s)\n" % (key, builds[0]))
        print("| event | " + " | ".join(builds) + " |")
        print("|---" * (len(builds) + 1) + "|")
        for kind in types:
            values = {label: statistics.median(row[kind][key] for row in rows[label]) for label in builds}
            base = values[builds[0]]
            cells = ["%.3f" % base]
            for label in builds[1:]:
                delta = values[label] - base
                marks = ("5%" if delta > abs(base) * 0.05 else "") + (" 0.1ms" if delta > 0.1 else "")
                cells.append("%.3f (%+.3f%s)" % (values[label], delta, " OVER " + marks.strip() if marks else ""))
            print("| %s | %s |" % (kind, " | ".join(cells)))
    print("\n### a button that takes its icon away, clicked once per turn (what each said, and in how many turns)\n")
    for label in builds:
        for kind in ("pointerdown", "mousedown"):
            said = collections.Counter(row["check"][kind] for row in rows[label])
            print("    %s %s %s" % (label, kind, dict(said)))
    print("\n### medians of each turn\n")
    for kind in types:
        for label in builds:
            print("    %s %s %s" % (kind, label, [row[kind]["median_ms"] for row in rows[label]]))


def main():
    for builds in GROUPS:
        table(builds)


if __name__ == "__main__":
    main()
