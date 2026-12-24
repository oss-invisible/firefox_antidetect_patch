# platform/breach-list

Category: platform
Prefs: none read directly
Test: juggler/tests/a_closed_window_leaves_no_breach_list_behind.test.mjs (node, 4 cases)

## What it does

A defect of Mozilla's (D76, not filed): every browser window that closes leaves its own copy of the
breach list in the parent process, and the parent's memory grows by about 0.4 MB for each window
closed. Every page and every context is a window here, so the cost adds up with use. With the hook
the instances answer from one shared instance: one `sync` listener, one reading of the list.

Cause: toolkit/components/passwordmgr/BreachAlertsData.sys.mjs puts an `on("sync")` listener on the
Remote Settings client of `fxmonitor-breaches` at the first `getAllBreaches()` of each instance and
never removes it. The listener keeps the instance, and the instance keeps its list.

## Hooks in Mozilla files

- `toolkit/components/passwordmgr/BreachAlertsData.sys.mjs` (anchor, the last line of the module): `ChromeUtils.importESModule("resource://gre/modules/juggler/StealthBreachList.sys.mjs").stealthShareBreachList(BreachAlertsData);`. One added line, no line of Mozilla's removed or changed. It breaks if Mozilla renames the class, `getAllBreaches` or `subscribe`.
- `juggler/moz.build` (folder automation/juggler): `"StealthBreachList.sys.mjs"` in the list of modules packaged under `modules/juggler`.
- Alternative rejected: a WeakRef in the listener. It changes three lines of Mozilla's and puts logic in Mozilla's file, against one hook and no line removed.

## Our own files

- `juggler/StealthBreachList.sys.mjs`: `stealthShareBreachList(BreachAlertsData)` wraps `getAllBreaches` and `subscribe` so that one instance, made at the first question, answers for all.
- `juggler/tests/a_closed_window_leaves_no_breach_list_behind.test.mjs`: twenty closed windows, a negative control without the line, what a sync brought, and the guard of the line.
