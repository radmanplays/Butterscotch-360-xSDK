#!/usr/bin/env sh
# Assembles a test package for the Xbox 360 port.
#
#   tools/xbox360/package.sh [build-dir] [output-dir]
#
# build-dir   directory holding butterscotch.xex (default: build-xbox360)
# output-dir  directory to write the package to (default: dist/xbox360)
#
# The package holds the .xex, the launch helper and its README. It does not hold data.win: that is
# the game's own data file and is not redistributed here. Put the data.win you are entitled to use
# beside the .xex before running.
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
build_dir=${1:-"$root/build-xbox360"}
out_dir=${2:-"$root/dist/xbox360"}

xex="$build_dir/butterscotch.xex"
if [ ! -f "$xex" ]; then
    echo "package: no butterscotch.xex in $build_dir; build first (see docs/PORTING_STATUS.md)" >&2
    exit 1
fi

mkdir -p "$out_dir"
cp "$xex" "$out_dir/butterscotch.xex"
cp "$root/tools/xbox360/README.txt" "$out_dir/README.txt"
cp "$root/tools/xbox360/run.sh" "$out_dir/run.sh"
chmod +x "$out_dir/run.sh"

echo "package: wrote $out_dir/butterscotch.xex ($(wc -c < "$xex" | tr -d ' ') bytes)"
echo "package: put your data.win in $out_dir, then run $out_dir/run.sh"
