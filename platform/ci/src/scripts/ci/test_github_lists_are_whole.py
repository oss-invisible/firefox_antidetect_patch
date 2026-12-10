#!/usr/bin/env python3
"""Every list the CI reads from GitHub's API is read whole, or one item is asked for by its name (rule ci-06).

GitHub gives a list in pages: 30 items unless per_page says more, 100 at most, `page` from 1. A candidate has 176 artifacts and 123 jobs, so a list read from its
first page alone is missing the items that come after the 100th. Measured: `source-commit` and `asset-linux-x86_64` of the green candidates 48417027834 and
48346209461 were on page 2, and reuse_run.py never found them (run 48447100097 compiled again a tree that was already built).

The fake below answers like GitHub: it pages, filters artifacts by `name=` and runs by `status=`, and refuses a path it does not know. Each test puts the item the
decision needs AFTER the first page (or after the 30th run) and calls the public boundary that uses the list: reuse_run.main, reuse_run.Github.green_runs,
latitude_node.GitHub.runners / jobs / active_runs, supersede.going_runs and supersede.main. Each test is a plain function with no fixture.

    python -m pytest scripts/ci/test_github_lists_are_whole.py
"""
from __future__ import annotations

import contextlib
import datetime as dt
import io
import json
import re
import sys
import urllib.parse
import zipfile
from pathlib import Path
from unittest import mock

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

import latitude_node as t  # noqa: E402
import py_junit  # noqa: E402
import reuse_run  # noqa: E402
import supersede  # noqa: E402

NOW = dt.datetime.now(dt.timezone.utc)
TREE, COMMIT, FILTER = "a" * 40, "b" * 40, "StealthA.*"
LEG = "linux-x86_64"


class Pages:
    """GitHub's lists. `routes` is [(regex of the path, the key of the answer, the items, the query parameters that filter {parameter: item field})]; the items are
    in the order the API lists them. A request outside the routes is an error: the fake knows no other answer."""

    def __init__(self, routes):
        self.routes, self.requests = routes, []

    def get(self, path: str) -> dict:
        split = urllib.parse.urlsplit("https://api.github.com/" + path.lstrip("/"))
        query = {k: v[0] for k, v in urllib.parse.parse_qs(split.query).items()}
        self.requests.append((split.path, query))
        for pattern, key, items, filters in self.routes:
            if not re.fullmatch(pattern, split.path.lstrip("/")):
                continue
            items = [i for i in items if all(str(i.get(field)) == query[param] for param, field in filters.items() if param in query)]
            per_page = min(int(query.get("per_page", 30)), 100)
            page = int(query.get("page", 1))
            return {"total_count": len(items), key: items[(page - 1) * per_page: page * per_page]}
        raise AssertionError("the fake GitHub has no list at %s (route it in the test)" % path)

    def pages_asked(self) -> list:
        """The `page` of each request, 1 when the request has none."""
        return [int(q.get("page", 1)) for _, q in self.requests]

    def transport(self, method, url, headers, body):
        """What latitude_node.GitHub takes as its transport: (status, bytes)."""
        assert method == "GET", "the fake GitHub only lists: %s %s" % (method, url)
        return 200, json.dumps(self.get(url.split("api.github.com", 1)[1])).encode()


def stamp(hours_ago: float) -> str:
    return (NOW - dt.timedelta(hours=hours_ago)).strftime("%Y-%m-%dT%H:%M:%SZ")


def zipped(files: dict) -> bytes:
    out = io.BytesIO()
    with zipfile.ZipFile(out, "w") as z:
        for name, text in files.items():
            z.writestr(name, text)
    return out.getvalue()


# --- reuse_run.py ----------------------------------------------------------------------------------------------------------------------------------------

def candidate(run_id: int) -> tuple:
    """(the artifacts GitHub lists for a candidate run: 176 of them, the ones reuse_run needs well after the 100th, and the zips of the ones it opens), as
    ([artifact], {artifact id: bytes})."""
    needed = list(reuse_run.NEEDED + reuse_run.GTEST_REPORTS)
    names = ["junit-%03d" % i for i in range(150)] + needed + ["log-%03d" % i for i in range(176 - 150 - len(needed))]
    artifacts = [{"id": run_id * 1000 + i, "name": n, "expired": False} for i, n in enumerate(names)]
    blobs = {}
    for a in artifacts:
        if a["name"] == "source-commit":
            blobs[a["id"]] = zipped({"source-commit.txt": COMMIT, "source-tree.txt": TREE, "gtest-filter.txt": FILTER})
        elif a["name"].startswith("gtest-reports-"):
            blobs[a["id"]] = zipped({"suite.json": json.dumps({"tests": 7, "disabled": 1})})
    return artifacts, blobs


def reuse_says(runs: list, artifacts_by_run: dict, blobs: dict) -> tuple:
    """The `reuse_run_id=` line main() prints for a push of main, on a GitHub that lists `runs` (green, newest first) and the artifacts of each; (output, stderr, the fake GitHub)."""
    github = Pages([(r"repos/o/r/actions/workflows/release\.yml/runs", "workflow_runs", runs, {"status": "conclusion"})]
                   + [(r"repos/o/r/actions/runs/%d/artifacts" % run["id"], "artifacts", artifacts_by_run.get(run["id"], []), {"name": "name"}) for run in runs])

    def gh(args, binary=False):
        path = args[0]
        zip_id = re.fullmatch(r"repos/o/r/actions/artifacts/(\d+)/zip", path)
        if zip_id:
            assert binary, "an artifact is a zip: gh must be asked for bytes (%s)" % path
            return blobs[int(zip_id.group(1))]
        return github.get(path)

    out, err = io.StringIO(), io.StringIO()
    argv = ["--event", "push", "--ref", "refs/heads/main", "--kind", "candidate", "--gtests", "true", "--gtest-filter", FILTER, "--repository", "o/r",
            "--run-id", "1", "--tree", TREE, "--commit", COMMIT]
    with mock.patch.object(reuse_run, "gh", gh), contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
        code = reuse_run.main(argv, now=NOW)
    assert code == 0
    return out.getvalue().strip(), err.getvalue().strip(), github


def green(run_id: int, hours_ago: float) -> dict:
    return {"id": run_id, "created_at": stamp(hours_ago), "event": "push", "head_branch": "main", "conclusion": "success"}


def test_reuse_run_finds_source_commit_on_the_second_page_of_a_run_with_176_artifacts():
    artifacts, blobs = candidate(48417027834)
    assert len(artifacts) == 176 and [i for i, a in enumerate(artifacts) if a["name"] == "source-commit"][0] >= 100, "the fixture is not the measured case"
    said, why, github = reuse_says([green(48417027834, 3)], {48417027834: artifacts}, blobs)
    assert said == "reuse_run_id=48417027834", (
        "scripts/ci/reuse_run.py: Github.artifacts must take each artifact it needs by its exact name (`artifacts?name=`): a run with 176 artifacts lists "
        "`source-commit` on page 2. Got: %r, %s; asked: %s" % (said, why, github.requests))


def test_reuse_run_asks_for_each_artifact_by_name():
    artifacts, blobs = candidate(7)
    _, _, github = reuse_says([green(7, 3)], {7: artifacts}, blobs)
    asked = [q.get("name") for path, q in github.requests if path.endswith("/runs/7/artifacts")]
    assert asked == list(reuse_run.NEEDED + reuse_run.GTEST_REPORTS), (
        "scripts/ci/reuse_run.py: Github.artifacts must read `artifacts?name=<name>` for each of NEEDED and GTEST_REPORTS (rule ci-06), not the run's whole list. Asked: %s" % asked)


def test_green_runs_reads_past_the_30th_green_run():
    runs = [green(1000 - i, 1 + i * 0.1) for i in range(45)]           # newest first: 45 green runs inside the six days
    right = runs[34]                                                    # the 35th: beyond what 30 per page lists
    artifacts, blobs = candidate(right["id"])
    said, why, github = reuse_says(runs, {right["id"]: artifacts}, blobs)
    assert said == "reuse_run_id=%d" % right["id"], (
        "scripts/ci/reuse_run.py: Github.green_runs must read page after page (`&per_page=100&page=N`) until a page is short or a run is older than MAX_AGE_DAYS, "
        "not the 30 most recent. Got: %r, %s" % (said, why))


def test_green_runs_stops_at_the_first_page_with_a_run_older_than_the_limit():
    young = [green(5000 - i, 1 + i * 0.1) for i in range(120)]          # 100 on page 1, 20 young ones on page 2
    old = [green(4000 - i, 24 * (reuse_run.MAX_AGE_DAYS + 1) + i) for i in range(100)]
    github = Pages([(r"repos/o/r/actions/workflows/release\.yml/runs", "workflow_runs", young + old, {"status": "conclusion"})])
    with mock.patch.object(reuse_run, "gh", lambda args, binary=False: github.get(args[0])):
        found = reuse_run.Github("o/r").green_runs()
    assert github.pages_asked() == [1, 2], "scripts/ci/reuse_run.py: Github.green_runs must read pages 1 and 2 and stop at the old run of page 2, it asked pages %s" % github.pages_asked()
    assert len(found) == 200 and found[120]["id"] == 4000, "Github.green_runs must hand over the runs of every page it read, in the API's order (%d)" % len(found)


# --- latitude_node.py --------------------------------------------------------------------------------------------------------------------------------------

def hub(routes) -> tuple:
    github = Pages(routes)
    return t.GitHub("o/r", "TOKEN", "ADMIN", github.transport, lambda s: None), github


def test_latitude_runners_lists_every_runner_and_finds_the_one_after_the_100th():
    runners = [{"id": i, "name": "old%03d" % i, "status": "offline", "busy": False, "labels": []} for i in range(120)]
    runners.append({"id": 500, "name": "ci5a1l", "status": "online", "busy": False, "labels": []})
    github, pages = hub([(r"repos/o/r/actions/runners", "runners", runners, {})])
    assert len(github.runners()) == 121, "scripts/ci/latitude_node.py: GitHub.runners must read every page (`&per_page=100&page=N`): it listed %d of 121 runners" % len(github.runners())
    assert github.runner_status("ci5a1l") == "online", "GitHub.runner_status must find the runner of the run on page 2: wait_online would give up on a runner that is online"
    assert github.runner_status("nobody") is None


def test_latitude_jobs_lists_the_123_jobs_of_a_candidate():
    jobs = [{"id": i, "name": "test-%03d" % i, "status": "completed"} for i in range(110)]
    jobs += [{"id": 900 + i, "name": "build-%s" % leg, "status": "in_progress"} for i, leg in enumerate(t.node_legs())]
    jobs += [{"id": 950 + i, "name": "later-%02d" % i, "status": "queued"} for i in range(123 - len(jobs))]
    assert len(jobs) == 123
    github, _ = hub([(r"repos/o/r/actions/runs/5/attempts/1/jobs", "jobs", jobs, {})])
    got = github.jobs(5, 1)
    assert len(got) == 123, "scripts/ci/latitude_node.py: GitHub.jobs must read every page (`&per_page=100&page=N`): it listed %d of 123 jobs" % len(got)
    assert sorted(t.jobs_by_leg(got)) == sorted(t.node_legs()), "the legs' jobs are on page 2: jobs_by_leg must see them, or the watch counts the run as having no leg"


def test_latitude_active_runs_lists_every_run_going_and_queued():
    going = [{"id": 1000 + i, "status": "in_progress"} for i in range(70)]
    queued = [{"id": 2000 + i, "status": "queued"} for i in range(35)]
    github, pages = hub([(r"repos/o/r/actions/workflows/release\.yml/runs", "workflow_runs", going + queued, {"status": "status"})])
    ids = [r["id"] for r in github.active_runs()]
    assert len(ids) == 105 and 2034 in ids and 1069 in ids, (
        "scripts/ci/latitude_node.py: GitHub.active_runs must read every page of each status (`&per_page=100&page=N`), 70 going and 35 queued: it listed %d, so cancel_stuck "
        "never looks at the rest" % len(ids))


# --- supersede.py -----------------------------------------------------------------------------------------------------------------------------------------

def test_supersede_going_runs_lists_every_run_going():
    going = [{"id": 1000 + i, "status": "in_progress"} for i in range(130)]
    queued = [{"id": 3000 + i, "status": "queued"} for i in range(3)]
    github = Pages([(r"repos/o/r/actions/workflows/release\.yml/runs", "workflow_runs", going + queued, {"status": "status"})])
    ids = [r["id"] for r in supersede.going_runs("o/r", lambda *args: github.get(args[-1]))]
    assert len(ids) == 133, "scripts/ci/supersede.py: going_runs must read every page (`&per_page=100&page=N`) of each status: it listed %d of 133 runs" % len(ids)


def test_supersede_reads_all_the_jobs_of_the_older_run_before_it_cancels_it():
    jobs = [{"name": "test-%03d" % i, "status": "completed", "steps": []} for i in range(110)]
    jobs.append({"name": "build-linux-x86_64", "status": "in_progress", "steps": [{"name": supersede.COMPILE_STEP, "status": "in_progress"}]})   # job 111: page 2
    github = Pages([
        (r"repos/o/r/actions/workflows/release\.yml/runs", "workflow_runs",
         [{"id": 10, "status": "in_progress", "event": "push", "display_title": "candidate on main (push)", "head_branch": "main"}], {"status": "status"}),
        (r"repos/o/r/actions/runs/10/jobs", "jobs", jobs, {}),
    ])
    cancelled, out = [], io.StringIO()
    with contextlib.redirect_stdout(out):
        code = supersede.main(["--repository", "o/r", "--run-id", "15", "--ref", "refs/heads/main"], api=lambda *args: github.get(args[-1]), cancel=cancelled.append)
    assert code == 0
    assert cancelled == [], (
        "scripts/ci/supersede.py: the jobs of a run must be read page after page (`&per_page=100&page=N`): the leg that is compiling is the 111th job, and a run read "
        "without it is cancelled with its compile cache unsaved. Printed: %s" % out.getvalue().strip())
    assert "run 10: keep" in out.getvalue()


def cases() -> list:
    """The tests above as cases for scripts/ci/test_ci.py (the plan job runs them; each knows its function's name for the junit); pytest still collects them by id."""
    return py_junit.cases_of(globals(), "github lists: ")


if __name__ == "__main__":
    bad = [c for c in cases() if not c[1]]
    for title, ok in cases():
        print("%s  %s" % ("ok  " if ok else "FAIL", title))
    sys.exit(1 if bad else 0)
