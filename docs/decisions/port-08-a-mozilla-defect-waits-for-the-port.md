# port-08: a defect of Mozilla's is fixed by the port, not by us

**Rule.** A defect of Firefox that stock Firefox has too is not ours to fix.
- It gets no patch of ours and no backport. The port to the Firefox release that contains Mozilla's fix brings the fix.
- One exception: a defect with a real cost for the user that Mozilla has not fixed yet. The cost is memory, CPU, or a product that does not work (a hang, a crash the user sees). Then the fix is a folder of ours whose `FOLDER.json` says `"relation": "defect"` ([series-02](series-02-every-folder-states-its-relation-to-mozilla.md)), and the pull request that adds it states the cost.
- Once Mozilla has a fix, the defect waits for the port that brings it, even when it has a cost. No backport is added to bring the fix earlier.
- The backports already in the series stay until the port that drops them ([backport-01](backport-01-upstream-code-as-is.md)). No new one is added for a defect.
- A test that meets such a defect is not made green by a patch. The defect is recorded as Mozilla's, with its bug, and the reviewer decides how the test treats it and records the defect to be reported upstream.
- Our own code (the Juggler, our hooks, our `Stealth*` files) is always fixed at its source.
- Not covered: a backport that brings code a feature of ours needs (for example the vendored crates of `fingerprint/webgpu/external-texture-vulkan`). It fixes no defect of Mozilla's, and [backport-01](backport-01-upstream-code-as-is.md) and [port-04](port-04-backport-as-commits.md) govern it.

**Enforced by.** No check yet. The reviewer reads every pull request that adds a folder or a `BACKPORT.json`, and refuses one that fixes a defect of Mozilla's without a cost, or with a backport.

**Why.** A patch or a backport of ours on a defect of Mozilla's becomes a conflict at every port, and a mystery once Mozilla fixes it its own way: the port then has to work out which of the two fixes is the live one. The port brings Mozilla's fix by itself, with nothing of ours to merge.

**Files.** `<folder>/FOLDER.json`, `platform/backports/`, `<folder>/BACKPORT.json`; [series-02](series-02-every-folder-states-its-relation-to-mozilla.md), [backport-01](backport-01-upstream-code-as-is.md), [port-04](port-04-backport-as-commits.md), [UPDATE.md](../UPDATE.md).

**Don't.**
- Patch a defect that stock Firefox has, to make a test green or to quiet a log.
- Add a backport for a defect, or bring Mozilla's fix in before the port that contains it.
- Add a `defect` folder without stating its cost in the pull request.
- Leave a defect of our own code standing because Firefox has a similar one.
