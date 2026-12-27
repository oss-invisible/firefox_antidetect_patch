"""The CI's .mozconfig, composed in layers.

The repository's .mozconfig is ONE file for the two development machines and
the CI. A leg extends it with the layers below, in this order, and each layer
writes the reason it exists into the file as comments, so the final
.mozconfig a build log prints explains itself.

  cache      the compile cache's sccache, by absolute path, or none
  symbols    line tables for C and C++ (crash dumps -> file:line)
  toolchain  the retail's PGO profile and LTO mode for this leg
  platform   target, host, and the Windows C++ runtime
  machine    parallelism of the runner, and Mozilla's object directory

A layer is a function (leg, plan) -> Layer. The order and the active lines
are fixed by scripts/ci/test_ci.py: a flag that changes is a decision, and
it changes the test with it.
"""
from __future__ import annotations

import re
from dataclasses import dataclass, field
from pathlib import Path
from typing import Callable, List

from legs import Leg

#: The object directory of Mozilla's build (scripts/ci/mozilla_paths.sh mounts obj-rel there; test_profile_use.py holds the
#: two, release.yml and the lock of Mozilla's build together).
OBJDIR = "/builds/worker/workspace/obj-build"


@dataclass
class Plan:
    compile_cache: str            # disk | off (scripts/release_plan.py)
    sccache_path: str = ""
    pgo_dir: Path = Path("pgo")
    # upstream_toolchain.pgo(leg, out) -> lines; injected so the tests run offline
    pgo: Callable = None
    # MOZ_PARALLEL_BUILD: GitHub's runners have 4 cores; on the node, node_parallel().
    parallel: int = 4


@dataclass
class Layer:
    name: str
    why: str
    lines: List[str] = field(default_factory=list)


def cache(leg: Leg, plan: Plan) -> Layer:
    lines = []
    if plan.compile_cache == "disk":
        if not plan.sccache_path:
            raise ValueError("compile_cache=disk needs the pinned sccache's path")
        lines = ["ac_add_options --with-ccache=%s" % plan.sccache_path,
                 "mk_add_options 'export RUSTC_WRAPPER=%s'" % plan.sccache_path]
    return Layer("cache", (
        "The repository's sccache lines name it without a path (the path is the "
        "machine's) and are removed here. With compile_cache=disk the pinned sccache "
        "comes back by ABSOLUTE path: by name, configure takes the one mach "
        "downloads into ~/.mozbuild, another version on two of the three legs. "
        "compile_cache=off compiles cold for real."), lines)


def symbols(leg: Leg, plan: Plan) -> Layer:
    # The first build with symbols lost all three legs out of memory, on runners with 16 GB (run 40437686466 of this repository).
    # The 138 of 4639 below was measured on a test build of the same crates (run 52078112562 of the repository of the probes).
    return Layer("symbols", (
        "Line tables and function names, the least that turns a crash dump into "
        "file:line; the shipped files carry none (Linux strips, Windows keeps the "
        ".pdb in the symbols artifact). The value reaches C and C++ only: with any "
        "debug symbols rust.configure asks rustc for debuginfo=2, and it stays so. "
        "The profile was recorded on Rust compiled that way: at line tables rustc "
        "makes other code, and 138 of 4639 functions of a test build lost their "
        "record."), [
        "ac_add_options --enable-debug-symbols=-gline-tables-only"])


def toolchain(leg: Leg, plan: Plan) -> Layer:
    return Layer("toolchain", (
        "PGO and LTO as the retail build of this tree: Mozilla's own profile, "
        "verified against its chain of trust, and the LTO mode its CI uses on this "
        "platform (scripts/upstream_toolchain.py). A function whose code is not the "
        "profiled one is compiled without its record and says so ('hash mismatch', "
        "hundreds in Mozilla's build too): the warning stays on, the console leaves "
        "those lines to the step's log file (scripts/ci/phase.py), and "
        "scripts/ci/profile_use.py holds their number to Mozilla's after the build."),
        list(plan.pgo(leg.leg, plan.pgo_dir)))


def platform(leg: Leg, plan: Plan) -> Layer:
    lines = []
    if leg.target:
        lines.append("ac_add_options --target=%s" % leg.target)
    if leg.host:
        lines.append("ac_add_options --host=%s" % leg.host)
    if leg.family == "linux":
        lines.append("export MOZ_STDCXX_COMPAT=1")
    if leg.family == "win":
        lines.append("ac_add_options --with-redist")
    return Layer("platform", (
        "The target, and the host the runner's compiler reports under a name rustc "
        "cannot translate (scripts/ci/legs.py). Windows ships the C++ runtime "
        "beside the binaries as the retail does (B306): without --with-redist a "
        "clean Windows could not start the browser. No "
        "--disable-default-browser-agent: the retail builds the agent, and adding "
        "it back here removed its page-readable image (B157). Linux sets "
        "MOZ_STDCXX_COMPAT=1 as the retail's build does (build/unix/mozconfig.stdcxx): "
        "without it the libraries ask for a libstdc++ newer than the oldest "
        "distributions have, where the retail starts (scripts/library_parity.py)."), lines)


# Measured on the node, cold linux-x86_64 at -j31 (03/11): anon peak 21.1 GB, 0.68 a job.
GB_PER_JOB = 0.7
# The node has no swap. What the link may hold while compiles still run, and a margin.
# They barely overlap: the link's anon reached 14.4 GB by the time the last compile
# ended, with 2.3 GB beside it at most; scaled to the Windows link's 37 GB against
# Linux's 23.6, that is 23. The link's peak comes half an hour after them, alone.
LINK_DURING_COMPILE_GB = 23
MARGIN_GB = 4


def node_parallel(cpus: int, ram_bytes: int) -> int:
    """Compile jobs on the node: one per CPU, while they fit beside the link's start."""
    room = ram_bytes / 2**30 - LINK_DURING_COMPILE_GB - MARGIN_GB
    return max(1, min(cpus, int(room / GB_PER_JOB)))


def machine(leg: Leg, plan: Plan) -> Layer:
    why = "The runner's 4 cores."
    if plan.parallel != 4:
        why = ("The node's compile jobs, min(CPU, (RAM GB - %d) / %s) because it has no swap."
               % (LINK_DURING_COMPILE_GB + MARGIN_GB, GB_PER_JOB))
    why += (" The objdir is Mozilla's, as the source tree is (scripts/ci/mozilla_paths.sh): every later step reads it "
            "as obj-rel, the same directory under its other name.")
    return Layer("machine", why, [
        "mk_add_options MOZ_PARALLEL_BUILD=%d" % plan.parallel,
        "mk_add_options MOZ_OBJDIR=%s" % OBJDIR])


LAYERS = (cache, symbols, toolchain, platform, machine)

_SCCACHE_ACTIVE = re.compile(r"^[^#]*sccache", re.I)


def compose(base: str, leg: Leg, plan: Plan) -> str:
    """The repository's .mozconfig with its active sccache lines removed, then
    every layer with its reason."""
    kept = [l for l in base.splitlines() if not _SCCACHE_ACTIVE.match(l)]
    out = kept + ["", "# --- release CI layers for %s (mold intentionally OFF - it segfaults libxul) ---" % leg.leg]
    for make in LAYERS:
        layer = make(leg, plan)
        out.append("# [%s] %s" % (layer.name, layer.why))
        out.extend(layer.lines)
    return "\n".join(out) + "\n"


def active(text: str) -> List[str]:
    return [l for l in text.splitlines() if l.strip() and not l.lstrip().startswith("#")]
