"""tools/layout.py places each feature in a folder: a folder that left the series takes the names of its features with it.

    python -m pytest tools/tests/test_layout.py
"""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import layout  # noqa: E402


def test_the_shadow_root_folder_that_left_the_series_is_named_nowhere():
    assert not (Path(layout.__file__).resolve().parents[1] / "automation" / "shadow-root").exists()
    assert [name for name, folder in layout.FEATURES.items() if folder == "automation/shadow-root"] == []
