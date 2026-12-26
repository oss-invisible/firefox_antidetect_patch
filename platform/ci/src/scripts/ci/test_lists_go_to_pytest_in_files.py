#!/usr/bin/env python3
"""No step of a workflow, and no shell script of scripts/ci, gives pytest on its command line a list read from a file or from a command: it gives it in a file (`@file`, one argument to a line).

A process of Windows takes 32767 characters of command line. The rows of a registry only grow, so a list that fits today fails a leg later: the core's regression rows passed that
size, and the gate's Windows leg ended in "python: Argument list too long" (exit 126) before a single test ran (candidate 51970256450). pytest reads `@file` since 8.2, and the locks
of the series pin a later one. A list written out in the step, short and fixed, stays on the command line.

The scan reads the script of a step as bash: a variable is a list from outside when mapfile, readarray or read fill it, when it is given the output of a command, or when it is given
another such variable. A line that runs pytest and expands one of them (every word of an array, or a scalar without quotes) or a command's output is a finding.

    python3 scripts/ci/test_lists_go_to_pytest_in_files.py
"""
from __future__ import annotations

import re
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
WORKFLOWS = ROOT / ".github" / "workflows"
LOCKS = HERE / "locks"
AT_FILE_SINCE = (8, 2)

NAME = r"[A-Za-z_]\w*"
HEREDOC = re.compile(r"(?<!<)<<(?!<)-?\s*['\"]?(%s)['\"]?" % NAME)
FILLS = re.compile(r"(?<![\w.-])(mapfile|readarray|read)(?![\w.-])([^<;|&]*)")
GIVEN = re.compile(r"(?<![\w$\-{\[])(%s)\+?=" % NAME)
LOOP = re.compile(r"\bfor\s+(%s)\s+in\s+([^;]*)" % NAME)
PYTEST = re.compile(r"(?<![\w./=$-])pytest(?![\w./:=\[-])")
RULE = ("no step of a workflow and no shell script of scripts/ci gives pytest, on its command line, a list read from a file or from a command: a process of Windows takes 32767 characters; "
        "write the list one argument to a line in a file and give pytest `@file`")


def commands(script: str) -> list:
    """The logical lines of a bash script: no comment, no body of a here-document, a line that ends in a backslash joined to the next."""
    out, held, until = [], "", None
    for line in script.splitlines():
        line = line.strip()
        if until is not None:
            until = None if line == until else until
            continue
        if not held and line.startswith("#"):
            continue
        if line.endswith("\\"):
            held += line[:-1] + " "
            continue
        line, held = held + line, ""
        mark = HEREDOC.search(line)
        until = mark.group(1) if mark else None
        out.append(line)
    return out + ([held] if held else [])


def unquoted(line: str) -> str:
    """`line` without what stands inside quotes, where the shell does not split a word into more. A `$(` inside double quotes opens a script of its own, with its own quotes."""
    out, inside, at = [], [""], 0
    while at < len(line):
        char, context = line[at], inside[-1]
        if context == "'":
            if char == "'":
                inside.pop()
        elif char == "\\":
            at += 1
        elif char == '"':
            inside.pop() if context == '"' else inside.append('"')
        elif char == "'" and context != '"':
            inside.append("'")
        elif line.startswith("$(", at) or (char == "(" and context != '"'):
            if context != '"':
                out.append(line[at:at + (2 if char == "$" else 1)])
            inside.append("(")
            at += 1 if char == "$" else 0
        elif char == ")" and context == "(":
            inside.pop()
            out.append(char)
        elif context != '"':
            out.append(char)
        at += 1
    return "".join(out)


def word(text: str) -> str:
    """The shell word `text` begins with: quotes and parentheses keep their blanks."""
    quote, depth = "", 0
    for at, char in enumerate(text):
        if quote:
            quote = "" if char == quote else quote
        elif char in "\"'":
            quote = char
        elif char in "()":
            depth += 1 if char == "(" else -1
        elif depth <= 0 and (char.isspace() or char in ";&|"):
            return text[:at]
    return text


def refers(text: str, names: set) -> bool:
    return any(re.search(r"\$\{?%s(?!\w)" % name, text) for name in names)


def variables(lines: list) -> tuple:
    """(the names that hold a list from outside the step's text, the names that hold a command that runs pytest)."""
    outside, runners = set(), set()
    for _ in range(3):  # a list handed from one variable to another, and on to a third
        for line in lines:
            for filled in FILLS.finditer(line):
                names = [w for w in filled.group(2).split() if re.fullmatch(NAME, w)]
                if filled.group(1) == "read":
                    outside.update(names)
                else:
                    outside.add(names[-1] if names else "MAPFILE")
            for given in GIVEN.finditer(line):
                value = word(line[given.end():])
                if re.search(r"\$\((?!\()|`|<\(", value) or refers(value, outside):
                    outside.add(given.group(1))
                if PYTEST.search(value):
                    runners.add(given.group(1))
            for loop in LOOP.finditer(line):
                if re.search(r"\$\((?!\()|`", loop.group(2)) or refers(loop.group(2), outside):
                    outside.add(loop.group(1))
    return outside, runners


def findings(script: str) -> list:
    """What each line of `script` that runs pytest puts on its command line from outside the step's text."""
    lines = commands(script)
    outside, runners = variables(lines)
    out = []
    for line in lines:
        bare = unquoted(line)
        by_name = any(re.search(r"\$\{%s\[[@*]\]\}|(?<![\w.-])%s\+=\(" % (name, name), line) for name in runners)
        at = PYTEST.search(bare)
        if not at and not by_name:
            continue
        for name in sorted(outside):
            if re.search(r"\$\{%s\[[@*]\]" % name, line) or re.search(r"\$\{?%s(?![\w\[}])|\$\{%s\}" % (name, name), bare):
                out.append("the list in $%s" % name)
        if at and re.search(r"\$\((?!\()|`", bare[at.end():]) or re.search(r"pytest\b.*\$\(\s*(?:cat\s|<)", line):
            out.append("the output of a command")
        if re.search(r"(?<![\w.-])xargs(?![\w.-]).*(?<![\w.-])pytest(?![\w.-])", bare):
            out.append("what xargs reads")
    return sorted(set(out))


def scripts() -> list:
    """[(where, script)]: the `run` of every step of every workflow, and every shell script of scripts/ci."""
    import yaml
    out = []
    for path in sorted(WORKFLOWS.glob("*.yml")):
        for job, body in (yaml.safe_load(path.read_text(encoding="utf-8")).get("jobs") or {}).items():
            for number, step in enumerate(body.get("steps") or []):
                if "run" in step:
                    out.append(("%s, job %s, step %s" % (path.name, job, step.get("name") or number), str(step["run"])))
    return out + [(path.name, path.read_text(encoding="utf-8")) for path in sorted(HERE.glob("*.sh"))]


def bad_forms() -> list:
    """[(what, script)]: every one of these hands pytest a list on its command line."""
    return [
        ("the words of an array that mapfile filled", 'mapfile -t ids < ids.txt\npython -m pytest "${ids[@]}" -q'),
        ("an array that readarray filled from a command, as a star", 'readarray -t files < <(grep -l x tests/*.py)\npytest -q ${files[*]}'),
        ("an array built by a `while read` loop", 'while read -r line; do ids+=("$line"); done < ids.txt\npython -m pytest "${ids[@]}"'),
        ("an unquoted variable that holds the output of a command, extended afterwards",
         'FILES="$(python3 list.py)"\nFILES="$FILES scripts/test_x.py"\npython3 -m pytest $FILES -q'),
        ("the output of cat on the line itself", "python -m pytest $(cat ids.txt)"),
        ("the output of a file read in quotes", 'python -m pytest "$(< ids.txt)"'),
        ("what xargs reads", "xargs python -m pytest < ids.txt"),
        ("a list appended to an array that holds the pytest command", 'mapfile -t ids < ids.txt\nPYTEST=(python -m pytest -q)\nPYTEST+=("${ids[@]}")\n"${PYTEST[@]}"'),
        ("a list after an array that holds the pytest command", 'ids=($(cat ids.txt))\nPYTEST=(python -u -m pytest -q)\nenv X=1 "${PYTEST[@]}" "${ids[@]}"'),
        ("a list on the line a backslash continues onto", 'mapfile -t ids < ids.txt\npython -m pytest -q \\\n  "${ids[@]}"'),
    ]


def good_forms() -> list:
    """[(what, script)]: none of these does."""
    return [
        ("a list written out in the step", "python -m pytest tests/test_a.py \\\n  tests/test_b.py -q"),
        ("the list read from a file and handed to pytest as @file", 'mapfile -t ids < ids.txt\necho "${#ids[@]} rows: ${ids[*]}"\npython -m pytest @ids.lf -q'),
        ("an array of options written in the step", 'opts=(-m e2e -q)\nPREFIX=(); [ x = y ] && PREFIX=(xvfb-run -a)\n"${PREFIX[@]}" python -m pytest "${opts[@]}" @files.txt'),
        ("a command's output on the other side of pytest, and in a quoted path",
         'out="$(python -m pytest --collect-only -q)"\nhome="$(pwd)"\npython -m pytest --rootdir "$home" --junitxml="$(dirname "$out")/j.xml" tests'),
        ("a message that only names pytest", 'echo "part ${PARTS[$I]}: pytest exit $(cat exit 2>/dev/null || echo missing)"'),
        ("a comment and the body of a here-document", "# python -m pytest \"${ids[@]}\"\npython - <<'PY'\npytest $(cat ids.txt)\nPY"),
    ]


def old_pytest_pins() -> tuple:
    """(the pins of pytest in the locks of the series, those older than the first that reads @file)."""
    pins = [(path.name, m.group(1)) for path in sorted(LOCKS.glob("*.txt")) for m in re.finditer(r"(?m)^pytest==([\w.]+)", path.read_text(encoding="utf-8"))]
    return pins, [p for p in pins if tuple(int(x) for x in p[1].split(".")[:2]) < AT_FILE_SINCE]


def of_the_series() -> list:
    """One finding per step or script of the series that hands pytest such a list."""
    return ["%s: %s" % (where, ", ".join(what)) for where, script in scripts() for what in [findings(script)] if what]


def test_no_step_gives_pytest_a_list_from_a_file_or_a_command():
    """The function a row of the regression registry names."""
    found = of_the_series()
    assert not found, "%s (%s)" % (RULE, "; ".join(found))


def cases() -> list:
    out = []

    def add(title, ok, detail=""):
        out.append((title + ("" if ok or not detail else " (%s)" % detail), bool(ok)))

    found = of_the_series()
    add("lists to pytest: " + RULE, not found, "; ".join(found))
    ran = {where.split(",")[0] for where, script in scripts() if any(PYTEST.search(unquoted(line)) for line in commands(script))}
    add("lists to pytest: the scan reads the lines that run pytest, in the gate and in the checks of the series among the rest", {"gate.yml", "checks.yml"} <= ran, ", ".join(sorted(ran)))
    for what, script in bad_forms():
        add("lists to pytest: found, %s" % what, findings(script), script)
    for what, script in good_forms():
        add("lists to pytest: not a finding, %s" % what, not findings(script), "%s -> %s" % (script, findings(script)))
    pins, old = old_pytest_pins()
    add("lists to pytest: every lock of the series that pins pytest pins one that reads `@file` (8.2 or later)", pins and not old, "pins %s" % pins)
    return out


def main() -> int:
    failures = 0
    found = cases()
    for name, ok in found:
        print(("ok    " if ok else "FAIL  ") + name)
        failures += not ok
    print("%d/%d cases as expected" % (len(found) - failures, len(found)))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
