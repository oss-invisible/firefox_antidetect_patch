"""The socket process is turned off for background tasks and nowhere else.

The preference belongs to toolkit's background-task defaults, which Firefox
reads only in a background task: a browser with the same line would do its
networking in the parent process.
"""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
TASK_DEFAULTS = "toolkit/components/backgroundtasks/defaults/backgroundtasks.js"
LINE = 'pref("network.process.enabled", false);'


def _added_lines():
    """(file of Firefox, line) for every line the series adds to it."""
    for patch in ROOT.glob("*/*/hooks.patch"):
        target = None
        for line in patch.read_text(encoding="utf-8").splitlines():
            if line.startswith("+++ b/"):
                target = line[6:]
            elif line.startswith("+"):
                yield target, line[1:]
    for source in ROOT.glob("*/*/src/**/*"):
        if source.is_file():
            relative = source.relative_to(ROOT).parts
            target = "/".join(relative[relative.index("src") + 1:])
            for line in source.read_text(encoding="utf-8", errors="replace").splitlines():
                yield target, line


def test_only_the_background_task_defaults_turn_the_socket_process_off():
    found = [target for target, line in _added_lines() if "network.process.enabled" in line and LINE in line]
    assert found == [TASK_DEFAULTS], found
