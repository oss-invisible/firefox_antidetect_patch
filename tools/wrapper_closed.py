"""A row of tools/open-defects.json closed or withdrawn on a test of another repository stands only while that test is what the row says it is.

The series cannot read those repositories on a pull request (tools/open_defects.py takes the name on its shape). The job `wrapper-closed` of release.yml reads
the wrapper's registry at the commit of the run and the junit of its legs, and checks every `closed_by: wrapper:tests/<file>.py[::<test>]`: the test is a row
of the wrapper's ci/regressions.json and, on each system that row names, it passed in this run and failed nowhere. A file with no test name means every row of
that file. A `closed_by: mcp:tests/<file>.py::<test>` or `core:tests/<file>.py::<test>` is a row of ci/regressions.json on the main of the MCP server (--mcp) or
of the core (--core): that repository runs the test in its own gate, not in this run. With such a row and no file to read it in, the check is red. The test of a
row `withdrawn` (tools/open_defects.py) passed in this run on Linux and on Windows; no row of a registry is asked for it, because a registry wants a test that was
red on the old code and a row that is not a defect has none.

A row withdrawn "as retail" names no test: it is read on the list of the wrapper's main (--package). ci/mozilla-defects.json has the entry D<n> of the row with
retail's counts (`counted.retail`: times of of, and the run), and the run of the row is one of them.

    python tools/wrapper_closed.py --file tools/open-defects.json --wrapper <folder holding ci/regressions.json> --results <folder of result-*-<system> folders> \
        [--mcp <folder holding ci/regressions.json of the MCP server>] [--core <folder holding ci/regressions.json of the core>] \
        [--package <folder holding ci/mozilla-defects.json of the wrapper's main>]
"""
import argparse
import json
import sys
import xml.etree.ElementTree as ET
from pathlib import Path

from failure import fail

PREFIX = "wrapper:"
# The other repositories a row may be closed in, by the prefix of closed_by (which is also the option that gives their registry): the name and the repository.
OTHERS = {"mcp": ("MCP server", "playwright_mcp"), "core": ("core", "core")}
SYSTEMS = ("linux", "windows")
RULE = "ci-14-the-regression-registry-and-the-known-defects"
AS_RETAIL = "as retail"


def failed(row, what, fix):
    return fail(f"tools/open-defects.json, row {row}", what, fix, RULE)


def module(path):
    return path[: -len(".py")].replace("/", ".")


def outcomes(results):
    """(classname, name, system, passed or None for a skip) of every testcase under `results`; the system is the suffix of the folder of the artifact."""
    for folder in sorted(Path(results).iterdir()):
        system = folder.name.rsplit("-", 1)[-1]
        for report in sorted(folder.rglob("*.xml")):
            for case in ET.parse(report).getroot().iter("testcase"):
                tags = {child.tag for child in case}
                passed = False if tags & {"failure", "error"} else None if "skipped" in tags else True
                yield case.get("classname", ""), case.get("name", ""), system, passed


def is_case(test, classname, name):
    """Whether the testcase is the test `tests/<file>.py::[Class::]name`, any parameter of it when the test names none."""
    path, *parts = test.split("::")
    wanted = parts[-1]
    return classname == ".".join([module(path), *parts[:-1]]) and (name == wanted or "[" not in wanted and name.split("[")[0] == wanted)


def problems(rows, registry, cases):
    found = []
    for row in rows:
        closed = row.get("closed_by", "")
        if not closed.startswith(PREFIX):
            continue
        name = closed[len(PREFIX):]
        listed = [entry for entry in registry if entry["test"] == name or ("::" not in name and entry["test"].startswith(name + "::"))]
        if not listed:
            found.append(failed(row["id"], "the test that closes it is not a row of the wrapper's ci/regressions.json",
                                "add the row of the test to ci/regressions.json of the wrapper, or name in closed_by a test registered there"))
        for entry in listed:
            mine = [(system, passed) for classname, case, system, passed in cases if is_case(entry["test"], classname, case)]
            if any(passed is False for _, passed in mine):
                found.append(failed(row["id"], f"{entry['test']} failed in this run", "correct the product until the test passes; the row stays closed only while it does"))
            for system in entry["os"]:
                if (system, True) not in mine:
                    found.append(failed(row["id"], f"{entry['test']} did not pass on {system} in this run",
                                        "run the test in the wrapper legs of release.yml on every system its row names, without a skip"))
    return found


def other_problems(rows, listed):
    """`listed` maps a prefix of OTHERS to the set of the tests of that repository's ci/regressions.json; a prefix it lacks is a registry that was not given."""
    found = []
    for row in rows:
        prefix, colon, test = row.get("closed_by", "").partition(":")
        if not colon or prefix not in OTHERS:
            continue
        who, repository = OTHERS[prefix]
        if prefix not in listed:
            found.append(failed(row["id"], f"the test that closes it is one of the {who}, and its ci/regressions.json was not given",
                                f"give --{prefix} the folder holding ci/regressions.json of the main of {repository}"))
        elif test not in listed[prefix]:
            found.append(failed(row["id"], f"the test that closes it is not a row of the {who}'s ci/regressions.json",
                                f"add the row of the test to ci/regressions.json of {repository} and merge it in its main, or name in closed_by a test registered there"))
    return found


def withdrawn_problems(rows, cases):
    """A row withdrawn stands on one test of the wrapper that passed on every system of SYSTEMS in this run and failed nowhere."""
    found = []
    for row in rows:
        if "withdrawn" not in row or row["withdrawn"].get("reason") == AS_RETAIL:
            continue
        test = row["withdrawn"]["test"]
        mine = [(system, passed) for classname, case, system, passed in cases
                if test.startswith(PREFIX) and is_case(test[len(PREFIX):], classname, case)]
        if any(passed is False for _, passed in mine):
            found.append(failed(row["id"], f"{test}, the test it is withdrawn on, failed in this run",
                                "the defect may be there: correct the product, or remove withdrawn and leave the row open"))
        for system in SYSTEMS:
            if (system, True) not in mine:
                found.append(failed(row["id"], f"{test}, the test it is withdrawn on, did not pass on {system} in this run",
                                    "run the test in the wrapper legs of release.yml on both systems without a skip, or remove withdrawn and leave the row open"))
    return found


def counted_problems(row, said, defects):
    entry = next((entry for entry in defects if entry.get("id") == said["mozilla"]), None)
    if entry is None:
        return [failed(row["id"], f"{said['mozilla']} is not an entry of the wrapper's ci/mozilla-defects.json",
                       "add the entry with retail's counts to the wrapper and merge it in its main, or remove withdrawn and leave the row open")]
    counts = (entry.get("counted") or {}).get("retail")
    if not (isinstance(counts, list) and counts and all(type(c.get("times")) is int and type(c.get("of")) is int and 1 <= c["times"] <= c["of"]
                                                        and c.get("run") for c in counts)):
        return [failed(row["id"], f"{said['mozilla']} holds no counts of retail (counted.retail: times of of, and the run)",
                       "count the defect in retail and write the counts in the entry, or remove withdrawn and leave the row open")]
    if said["run"] not in [c["run"] for c in counts]:
        return [failed(row["id"], f"the run of the row is none of the runs of the counts of {said['mozilla']}", "name in run one of the runs that counted retail")]
    return []


def package_problems(rows, package):
    """A row withdrawn "as retail" stands on retail's counts of a D<n> in the list of the wrapper's main."""
    found = []
    for row in rows:
        said = row.get("withdrawn")
        if said is None or said.get("reason") != AS_RETAIL:
            continue
        if not package:
            found.append(failed(row["id"], f"it is withdrawn {AS_RETAIL}, and the files of the wrapper's main were not given",
                                "give --package the folder holding ci/mozilla-defects.json of its main"))
        else:
            found += counted_problems(row, said, json.loads(Path(package, "ci", "mozilla-defects.json").read_text(encoding="utf-8")))
    return found


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--file", required=True)
    parser.add_argument("--wrapper", required=True)
    parser.add_argument("--results", required=True)
    parser.add_argument("--package")
    for prefix in OTHERS:
        parser.add_argument(f"--{prefix}")
    options = parser.parse_args(argv)
    listed = {}
    for prefix, (who, _) in OTHERS.items():
        folder = getattr(options, prefix)
        if folder:
            try:
                listed[prefix] = {entry["test"] for entry in json.loads(Path(folder, "ci", "regressions.json").read_text(encoding="utf-8"))}
            except (OSError, ValueError, KeyError, TypeError) as error:
                print(f"RED: ci/regressions.json of the {who} cannot be read from {folder}: {error!r}")
                return 1
    try:
        rows = json.loads(Path(options.file).read_text(encoding="utf-8"))
        registry = json.loads(Path(options.wrapper, "ci", "regressions.json").read_text(encoding="utf-8"))
        cases = list(outcomes(options.results))
        wrong = problems(rows, registry, cases) + other_problems(rows, listed) + withdrawn_problems(rows, cases) + package_problems(rows, options.package)
    except (OSError, ValueError, KeyError, TypeError, AttributeError, ET.ParseError) as error:
        print(f"RED: the tests that close the defects cannot be read: {error}")
        return 1
    if wrong:
        print("RED:\n  " + "\n  ".join(wrong))
        return 1
    closed = [str(row.get("closed_by", "")) for row in rows]
    others = "".join(f", {sum(name.startswith(prefix + ':') for name in closed)} by one of the {who}" for prefix, (who, _) in OTHERS.items())
    print(f"ok: {sum(name.startswith(PREFIX) for name in closed)} rows closed by a test of the wrapper{others}, "
          f"{sum('withdrawn' in row for row in rows)} withdrawn, {len(cases)} results read")
    return 0


if __name__ == "__main__":
    sys.exit(main())
