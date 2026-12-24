# platform/build-config

Category: own files only
Prefs: none read directly
Test: juggler/tests/updater_refuses_what_follows_the_check.test.mjs (MAR channels, no --disable-updater, maintenance-service or update-agent); juggler/tests/trr_connection_info_is_not_cached_in_this_build.test.mjs; scripts/toolchain_parity.py (Rust SIMD); scripts/validate_release.py (one BuildID, MAR channel)

## What it does

The repository's `.mozconfig`: the build options of the retail win64 release
(official build, release channel, source repository and changeset of the retail,
one BuildID per build, updater and agents compiled, Rust SIMD), with the Windows
font bundle enabled, no installer, no debug symbols and the sccache compile
cache. `scripts/ci/mozconfig.py` appends the per-target options of each leg. The
comments in the file give the reason of each option.

## Hooks in Mozilla files

None: `.mozconfig` is a file of ours.

## Our own files

- `.mozconfig`
