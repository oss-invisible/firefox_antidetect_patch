"""One line for every extension whose content type differs between the image and the two live machines."""
import pathlib
import sys

NAMES = ("image", "live-windows-2025", "live-windows-11-arm")


def read(path):
    rows = {}
    for line in path.read_text(encoding="utf-8").splitlines():
        if line.startswith("#"):
            print(path.name, line)
            continue
        extension, content_type = line.split("\t", 1)
        rows[extension] = content_type
    return rows


def main(folder, out):
    tables = [read(pathlib.Path(folder) / ("types-%s.tsv" % name)) for name in NAMES]
    lines = ["extension\t" + "\t".join(NAMES)]
    for extension in sorted(set().union(*tables)):
        values = [table.get(extension, "-") for table in tables]
        if len(set(values)) > 1:
            lines.append(extension + "\t" + "\t".join(values))
    pathlib.Path(out).write_text("\n".join(lines) + "\n", encoding="utf-8")
    for name, table in zip(NAMES, tables):
        print("%s: %d extensions with a content type" % (name, len(table)))
    print("differ: %d" % (len(lines) - 1))
    print("\n".join(lines[:200]))


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
