# platform/backports/superseded-layer-requests

Category: backport
Prefs: none read directly
Test: xpcshell:dom/ipc/tests/test_stealth_render_layers_order.js (a stop-rendering request that a later request has superseded does not win)

## What it does

Mozilla bug 2093688, commit 131d630c16d3dec8da7ece0a01594eae54acdcf5, carried as its diff before the tag has it (FIREFOX_162_0_RELEASE). The parent sends each
request to draw or to stop drawing on two channels, PBrowser and, to interrupt JavaScript, PProcessHangMonitor, and the two are not
ordered with each other. A late copy of an older request could leave a page hidden for its own process while the parent took it as
drawn: a page brought back to the front after its popup closed answered a click after up to 30 seconds. The fix numbers the requests
and the child applies only the newest.

Not ours: the folder has no budget. BACKPORT.json names the commit and the sha256 of its diff of each file, upstream-131d630c16d3.diff is that
diff, and where the tag lacks some of the commit's context lines (`context` in BACKPORT.json), the replay check gives the same file from that diff as from hooks.patch. Its purpose is broken-defect, and
the bug is in BROKEN_DEFECTS of tools/folders.py (docs/decisions/port-08-a-mozilla-defect-waits-for-the-port.md).
The folder goes when the Mozilla tag has the commit: `engine.py port --to <tag>` and `engine.py check --against <tag>` fail on a tag
that does, and so does `check` once `mozilla_tag` is at `fixed_in`.

## Hooks in Mozilla files

- `dom/ipc/BrowserBridgeParent.cpp` (the order of the layer requests, hard): the diff of the commit.
- `dom/ipc/BrowserChild.cpp` (the order of the layer requests, hard): the diff of the commit.
- `dom/ipc/BrowserChild.h` (the order of the layer requests, hard): the diff of the commit.
- `dom/ipc/BrowserParent.cpp` (the order of the layer requests, hard): the diff of the commit.
- `dom/ipc/BrowserParent.h` (the order of the layer requests, hard): the diff of the commit.
- `dom/ipc/PBrowser.ipdl` (the order of the layer requests, hard): the diff of the commit.
- `dom/ipc/PProcessHangMonitor.ipdl` (the order of the layer requests, hard): the diff of the commit.
- `dom/ipc/ProcessHangMonitor.cpp` (the order of the layer requests, hard): the diff of the commit.

## Shape

chosen: hooks=0 files=8 removed=28 conflicts=0; the same change as a fix of our own (category defect): hooks=25 files=8 removed=28 conflicts=0; why the backport has no budget and leaves at the port that brings the commit, and a fix of our own would have to be carried at every port.
