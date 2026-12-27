"""Start-up time of the same engine with and without the languages in its omni.ja, on the same machine, interleaved."""
import json
import os
import statistics
import time

from invisible_playwright import InvisiblePlaywright

ARMS = {"plain": os.environ["FF_PLAIN"], "languages": os.environ["FF_LANGS"]}
LOCALES = ["en-US", "de-DE"]
PAGE = "data:text/html,<form><input required></form>"
RUNS = int(os.environ.get("RUNS", "30"))


def one(binary, locale):
    start = time.perf_counter()
    with InvisiblePlaywright(seed=42, locale=locale, binary_path=binary, headless=True, humanize=False) as browser:
        entered = time.perf_counter()
        page = browser.new_page()
        page.goto(PAGE)
        message = page.eval_on_selector("input", "e => e.validationMessage")
        done = time.perf_counter()
    return {"total": done - start, "launch": entered - start, "page": done - entered}, message


def main():
    for binary in ARMS.values():  # one launch per arm, not counted
        one(binary, "en-US")
    times = {(arm, loc): [] for arm in ARMS for loc in LOCALES}
    messages = {}
    for i in range(RUNS):
        order = list(ARMS) if i % 2 == 0 else list(reversed(ARMS))
        for loc in LOCALES:
            for arm in order:
                seconds, messages[(arm, loc)] = one(ARMS[arm], loc)
                times[(arm, loc)].append(seconds)
    out = []
    for loc in LOCALES:
        for key in ("total", "launch", "page"):
            med = {arm: statistics.median(t[key] for t in times[(arm, loc)]) for arm in ARMS}
            paired = [b[key] / a[key] - 1 for a, b in zip(times[("plain", loc)], times[("languages", loc)])]
            row = {"locale": loc, "what": key, "plain_median_s": round(med["plain"], 3), "languages_median_s": round(med["languages"], 3),
                   "delta_of_medians_pct": round(100 * (med["languages"] / med["plain"] - 1), 1),
                   "median_of_paired_pct": round(100 * statistics.median(paired), 1), "runs": RUNS}
            out.append(row)
            print("STARTUP", json.dumps(row))
    for (arm, loc), message in messages.items():
        print("MESSAGE", arm, loc, ascii(message))
    with open("startup.json", "w", encoding="utf-8") as fh:
        json.dump({"rows": out, "times": {f"{a} {l}": v for (a, l), v in times.items()}}, fh)


main()
