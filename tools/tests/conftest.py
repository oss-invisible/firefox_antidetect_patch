"""The marks and the shared fixture of tools/tests.

`restates_churn`: the test says again, over the whole series, what check's churn rule (C18) says, so it is red for the same hunks as C18. The export
gate lets such a test through as a `TODO after export` line when check's own churn failure was tolerated and nothing else is red
(tools/export_gate.py restating_churn reads the mark from the syntax tree; docs/decisions/series-01-export-is-the-only-writer.md).

`series`: a copy of this series that a test may change or write in (hard links, its own git repository with the origin/main `check` compares with); the real tree is never written.
"""
import os
import shutil
import subprocess
import sys
from pathlib import Path

import pytest

REPO = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO / "tools"))
import engine  # noqa: E402

SKIP = {".git", "__pycache__", ".pytest_cache", "node_modules"}


def git(*args, cwd, check=True):
    done = subprocess.run(["git", *args], cwd=cwd, capture_output=True, text=True)
    assert done.returncode == 0 or not check, "git %s failed: %s" % (" ".join(args), done.stderr)
    return done.stdout.strip()


def link_or_copy(src, dst):
    try:
        os.link(src, dst)
    except OSError:
        shutil.copy2(src, dst)


@pytest.fixture(scope="module")
def series(tmp_path_factory):
    """A copy of this series that the test may change."""
    root = tmp_path_factory.mktemp("series")
    copy = root / "series"
    shutil.copytree(REPO, copy, ignore=lambda d, names: [n for n in names if n in SKIP], copy_function=link_or_copy)
    git("init", "-q", ".", cwd=copy)
    objects = Path(git("rev-parse", "--git-common-dir", cwd=REPO))
    objects = (objects if objects.is_absolute() else REPO / objects) / "objects"
    (copy / ".git" / "objects" / "info").mkdir(parents=True, exist_ok=True)
    (copy / ".git" / "objects" / "info" / "alternates").write_bytes((objects.as_posix() + "\n").encode("utf-8"))
    git("update-ref", "refs/remotes/origin/main", git("rev-parse", engine.compare_ref() + "^{commit}", cwd=REPO), cwd=copy)
    return copy


def pytest_configure(config):
    config.addinivalue_line("markers", "restates_churn: the test says again over the whole series what check's C18 (no churn row) says; the export gate "
                                       "lets it through exactly when check's own C18 was tolerated")
