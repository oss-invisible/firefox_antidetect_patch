# fingerprint/js-surface/clipboard-html

Category: spoof
Prefs: none (no pref, no engine gate: a GTK build behaves like Windows)
Test: wrapper `tests/test_copied_html_is_shaped_as_on_windows_e2e.py::test_copied_html_is_shaped_as_on_windows` (expected values read on retail Windows Firefox) and gtest `StealthHtmlClipboard.*`

## What it does

A Windows Firefox writes CF_HTML on the clipboard (`nsDataObj::BuildPlatformHTML`): the fragment inside `<html><body>` with the StartFragment and EndFragment comments, after a header of offsets. A page reads that envelope in the paste event, in `beforeinput` and in `navigator.clipboard.read()`, with LF line breaks; a contenteditable gets the fragment alone, because its editor reads `kNativeHTMLMime` and takes what is between the two comments. A Linux Firefox writes the bare fragment. A drag keeps the serializer's text: on Windows a drop in a page carries no envelope.

- The GTK clipboard writer wraps the fragment (`StealthWrapHTMLFragment`).
- `DecodeHTMLData` turns CRLF into LF, as the CF_HTML reader of Windows does.
- `kNativeHTMLMime` is offered and answered on read from the `text/html` target (`StealthHtmlClipboard.cpp`), so the editor takes the Windows path with Mozilla's code unchanged.

## Hooks in Mozilla files

- `widget/gtk/nsClipboard.cpp`: the include; the head of `nsClipboard::GetNativeClipboardData` (the read of `kNativeHTMLMime`); the head of `FlavorMatchesTarget` (the flavor is there when the `text/html` target is); the fragment `SelectionGetEvent` writes goes through `StealthWrappedHTMLFragment`.
- `widget/gtk/nsGtkHtmlUtils.cpp`: the include, and the result of `DecodeHTMLData` goes through `StealthCFHTMLLineBreaks`.
- `widget/gtk/moz.build`: our source and header. `widget/tests/gtest/moz.build`: our gtest.

## Mozilla code we repeat

`StealthWrapHTMLFragment` and `StealthBuildNativeHTML` repeat the envelope, the header and the widths of `nsDataObj::BuildPlatformHTML` (mirror `buildplatformhtml`): that function is a member of a class only the Windows build compiles.
