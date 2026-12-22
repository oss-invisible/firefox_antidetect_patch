# fingerprint/js-surface/clipboard-html

Category: spoof
Prefs: none (no pref, no engine gate: a GTK build behaves like Windows)
Test: wrapper `tests/test_copied_html_is_shaped_as_on_windows_e2e.py::test_copied_html_is_shaped_as_on_windows` (expected values read on retail Windows Firefox) and gtest `StealthHtmlClipboard.*`

## What it does

A Windows Firefox writes CF_HTML on the clipboard (`nsDataObj::BuildPlatformHTML`): the fragment inside `<html><body>` with the StartFragment and EndFragment comments, after a header of offsets. A page reads that envelope in the paste event, in `beforeinput` and in `navigator.clipboard.read()`, with LF line breaks; a contenteditable gets the fragment alone, because its editor reads `kNativeHTMLMime` and takes what is between the two comments. A Linux Firefox writes the bare fragment. A drag keeps the serializer's text: on Windows a drop in a page carries no envelope.

- The GTK clipboard writer wraps the fragment (`StealthWrapHTMLFragment`).
- `DecodeHTMLData` turns CRLF into LF, as the CF_HTML reader of Windows does.
- `kNativeHTMLMime` is offered on read, synchronous and asynchronous (`StealthHtmlClipboard.cpp`), so the editor takes the Windows path with Mozilla's code unchanged.

## Hooks in Mozilla files

`widget/gtk/nsClipboard.cpp`, `widget/gtk/nsGtkHtmlUtils.cpp`, `widget/gtk/moz.build`, `widget/tests/gtest/moz.build`.
