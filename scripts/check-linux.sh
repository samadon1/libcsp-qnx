#!/bin/bash
# Checks everything that can be checked without a QNX licence, on a plain
# Linux host. This is what CI runs.
#
#   scripts/check-linux.sh [upstream-ref]
#
# 1. The patches apply to upstream libcsp (the commit pinned in UPSTREAM, or
#    the ref given, for example "develop" to look for drift).
# 2. Patched libcsp still builds on Linux and passes its unit tests, so the
#    QNX changes do not break the platform everybody else uses.
# 3. The demo ground station builds against unpatched upstream.
set -euo pipefail

ROOT=$(cd "$(dirname "$0")/.." && pwd)
repo="" commit=""
# shellcheck source=/dev/null
. "$ROOT/UPSTREAM"
REF=${1:-$commit}
WORK=$ROOT/build/check-linux
rm -rf "$WORK" && mkdir -p "$WORK/patched" && cd "$WORK/patched"

echo "== fetch $repo at $REF"
git init -q && git remote add origin "$repo"
git fetch -q --depth 1 origin "$REF" && git checkout -q FETCH_HEAD
git log --format='   upstream commit %H (%cd)' -1

echo "== apply patches"
for p in "$ROOT"/patches/*.patch; do
	git apply --check "$p"
	git apply "$p"
	echo "   ok $(basename "$p")"
done

echo "== build patched libcsp on Linux"
cmake -S . -B build -G Ninja -DCSP_BUILD_SAMPLES=ON > "$WORK/cmake.log"
ninja -C build > "$WORK/ninja.log" || { tail -30 "$WORK/ninja.log"; exit 1; }

echo "== run on Linux"
if [ -x build/unittests/csp_tests ]; then
	build/unittests/csp_tests | tail -1
else
	echo "   unit tests not built (install the 'check' library to run them)"
fi
build/examples/csp_server_client -T 3 | tail -1

if [ "$REF" = "$commit" ]; then
	echo "== build the ground station against unpatched upstream"
	"$ROOT/scripts/build-ground.sh" | tail -1
fi
echo "All Linux checks passed."
