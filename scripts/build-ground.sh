#!/bin/bash
# Builds the demo ground station (gs) for this Linux host against upstream
# libcsp at the pinned commit, with no patches applied.
set -euo pipefail

ROOT=$(cd "$(dirname "$0")/.." && pwd)
repo="" commit=""
# shellcheck source=/dev/null
. "$ROOT/UPSTREAM"
UP=$ROOT/build/upstream-pristine

if [ ! -d "$UP/.git" ]; then
	mkdir -p "$UP" && cd "$UP"
	git init -q && git remote add origin "$repo"
	git fetch -q --depth 1 origin "$commit" && git checkout -q FETCH_HEAD
fi

# Plain host build: make sure no QNX cross settings leak in.
env -u QNX_STAGE -u PKG_CONFIG_LIBDIR -u PKG_CONFIG_SYSROOT_DIR \
	cmake -S "$ROOT/demo" -B "$ROOT/build/ground" -G Ninja -DCSP_SOURCE_DIR="$UP" \
	-DCMAKE_C_COMPILER=cc > "$ROOT/build/cmake-ground.log"
ninja -C "$ROOT/build/ground"
echo "Ground station: build/ground/gs"
