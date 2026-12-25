# ci-14: the registry of regression tests only grows, and no release is made while a known defect is open

**Rule.** `tools/regressions.json` holds one row per defect closed with a test: `test`, `os`, `defect`, `fix`, `pr`, `added`. It only grows against main's, and GitHub proves every new row red on the old code (`checks.yml`, jobs `regressions-prove-linux` and `regressions-prove-windows`). `tools/open-defects.json` holds one row per known defect: `id`, `area`, `since`, and at most one of `closed_by` and `accepted`. The file is public, so a row says no more than the area. A row with neither is open, and a release with an open row is refused. *Question:* does every defect you know of have its row, and which run shows the row's test red on the old code?
- A row of main is never deleted. It is closed by `closed_by`, a test of `tools/regressions.json` that the same change adds there, or `wrapper:tests/<file>.py`, a test of the wrapper. The series cannot read the wrapper's tests: whoever judges the diff checks that one. *Question:* which change adds the row's test to the registry?
- `accepted` is the owner's decision to release with the defect, with its date, the release that leaves the defect in, and the one reason `open_defects.py` builds from that number; every run prints it. *Question:* where is that decision written?
- The check reads the list of main at the commit the run pinned, never the branch's. It runs in the job `open-defects` of `checks.yml`, in the job `plan` of `release.yml` before any build, and in `publish.yml` before the release is made. A candidate prints the open rows and goes on. *Question:* can a release be made by a path that runs none of the three?

**Why.** A version with a defect that was already known was published: nothing but a person's memory stood between the list of defects and the release.

**Files.** `tools/open-defects.json`, `tools/open_defects.py`, `tools/tests/test_open_defects.py`, `tools/regressions.json`, `platform/ci/src/.github/workflows/checks.yml`, `release.yml`, `publish.yml`.

**Don't.**
- Add an option, a condition or a `continue-on-error` that lets a release pass an open row. *Question:* is the step still the one `test_open_defects.py` compares whole?
- Close a row with a test that was already in the registry, or delete the row. *Question:* is that test new in this change?
