#!/usr/bin/env bash
# The paths of Mozilla's build: the source tree and the object directory of a build leg are the ones the retail build ran in.
#
#     bash mozilla_paths.sh WORKSPACE      # once, as a step, before anything configures or compiles
#
# Why: the profile is Mozilla's, and it names every static C and C++ function with the path of its source file
# (/builds/worker/checkouts/gecko/...). Built anywhere else, those functions find no record and are compiled as if they had
# never run (80, measured: the profile reached no static function of SQLite, speex, the video decoders or webp). Mozilla's
# own flags do not say this; the paths are the only way (scripts/ci/profile_use.py holds the build to it).
#
# The runner's workspace stays where it is: it is mounted a second time at Mozilla's path, so that the actions, which work on
# the workspace, and the steps, which work in Mozilla's path, see the same files. The object directory is obj-rel inside the
# tree, mounted at Mozilla's path too: the steps that read obj-rel/... read the build's own. mach asks the real path of its
# tree, and a mount has no other one to give away, where a symbolic link would.
set -euo pipefail

SRC=/builds/worker/checkouts/gecko
OBJ=/builds/worker/workspace/obj-build

die() { echo "mozilla_paths: ERROR: $*" >&2; exit 1; }

[ $# = 1 ] && [ -d "$1" ] || die "usage: mozilla_paths.sh WORKSPACE (a directory)"
work="$1"

sudo mkdir -p "$SRC" "$OBJ"
sudo chown "$(id -u):$(id -g)" /builds/worker /builds/worker/checkouts /builds/worker/workspace
mkdir -p "$work/obj-rel"
sudo mount --bind "$work" "$SRC"
sudo mount --bind "$work/obj-rel" "$OBJ"

# Said once, by the file system itself: the same directory under both names, and the name the build will read is Mozilla's.
[ "$SRC" -ef "$work" ] || die "$SRC is not $work"
[ "$OBJ" -ef "$work/obj-rel" ] || die "$OBJ is not $work/obj-rel"
[ "$(cd "$SRC" && pwd -P)" = "$SRC" ] || die "$SRC resolves to $(cd "$SRC" && pwd -P)"
[ "$(cd "$OBJ" && pwd -P)" = "$OBJ" ] || die "$OBJ resolves to $(cd "$OBJ" && pwd -P)"
echo "mozilla_paths: $work is also $SRC, and $work/obj-rel is also $OBJ"
