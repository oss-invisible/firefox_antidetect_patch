# automation/docshell-attrs

Category: juggler
Prefs: none read directly
Test: wrapper:tests/test_file_chooser.py::test_without_interception_the_file_inputs_remain_normal; node `juggler/tests/docshell_settings_follow_every_local_docshell.test.mjs`

## What it does

Juggler sets one flag on a docshell, `fileInputInterceptionEnabled`, read by
`HTMLInputElement` when the file picker of an `<input>` is about to open. It is
false from construction.

## Our files

- `docshell/base/StealthDocShellAttrs.cpp`: the accessors.

## Hooks in Mozilla files

- `docshell/base/nsIDocShell.idl`: the attribute.
- `docshell/base/nsDocShell.h`: the bit-field, with a default member
  initialiser.
- `docshell/base/moz.build`: the .cpp.

## Tests

Without any of these hooks the engine does not build. The file chooser test
covers the value the flag controls, with a run where the flag is off.
