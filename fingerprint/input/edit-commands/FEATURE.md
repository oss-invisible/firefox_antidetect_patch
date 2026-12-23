# fingerprint/input/edit-commands

Category: spoof
Prefs: none read directly (on when the stealth engine is, StealthEngineActive)
Test: wrapper e2e tests/test_the_editing_keys_move_as_on_retail_windows_e2e.py (the editing keys of a text field, a textarea and an editable element against the readings of retail Firefox 159 for Windows)

## What it does

A page reads the caret, the selection and the text after a key. Two things in a Linux build of Firefox answer those keys as no Windows browser does, and each is stopped where it is born:

- The native key bindings of the toolkit: `WidgetKeyboardEvent::InitEditCommandsFor` answers with no command while the engine is on, as the Windows widget does (it has none).
- The shortcut table: `ShortcutKeyDefinitions.cpp` picks its rows by platform macro. The GTK build compiles it through `dom/events/StealthShortcutKeyDefinitions.cpp`, which reads it as a Windows build does. No row is copied, so a row Mozilla changes comes with the port.

## Hooks in Mozilla files

- `widget/WidgetEventImpl.cpp`: the include, and one line at the head of `InitEditCommandsFor`.
- `dom/events/moz.build`: one `include` of `StealthShortcutKeyDefinitions.mozbuild`, which swaps the source file on GTK.
