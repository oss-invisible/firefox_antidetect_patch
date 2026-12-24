# fingerprint/js-surface/eval-name

Category: spoof
Prefs: none read directly
Test: the wrapper's e2e tests/test_the_evaluated_code_has_no_debugger_name_e2e.py (the stack of `page.evaluate('new Error().stack')` names the code "eval code"; a filename given by the caller passes untouched)

## What it does

Juggler runs the page's code through the debugger (`Debugger.Object.executeInGlobal`, `executeInGlobalWithBindings`). Without a filename of its own, Mozilla names that code "debugger eval code", and a page reads the name through `Error.stack`, so it tells a driven browser from a user's one. The evaluated code gets the name of ordinary eval code, "eval code". A filename given by the caller still wins.

The script's introduction type stays Mozilla's "debugger eval": no page can read it.

## Hooks in Mozilla files

`js/src/debugger/Frame.cpp`, function `EvaluateInEnv` (declared value): the second line of `const char* filename = ...` is Mozilla's conditional expression with our literal in the default branch, `evalOptions.filename() ? evalOptions.filename() : "eval code";`. The name is born here for every caller of the debugger's evaluation; a filename passed by Juggler would have to be repeated at each of its calls.

## Our own files

None.
