#!/bin/bash
# Builds libcsp for QNX 8.0.
#
#   source ~/qnx800/qnxsdp-env.sh
#   ./build.sh [arch ...]            arch: x86_64 (default) aarch64le
#
# Steps: fetch upstream libcsp at the commit pinned in UPSTREAM, apply
# patches/, add the QNX sources from qnx/arch, build the dependencies, then
# build the library, unit tests, examples and samples with qcc, then cspd.
# Set CSP_NO_DEPS=1 to skip the dependencies (no unit tests, ZeroMQ or YAML).
set -euo pipefail

: "${QNX_TARGET:?source qnxsdp-env.sh first}"
ROOT=$(cd "$(dirname "$0")" && pwd)
ARCHS=("${@:-x86_64}")
repo="" commit=""
# shellcheck source=/dev/null
. "$ROOT/UPSTREAM"
UP=$ROOT/build/upstream
STAGE=$ROOT/build/stage

if [ ! -d "$UP/.git" ]; then
	echo "== fetching $repo at $commit"
	mkdir -p "$UP" && cd "$UP"
	git init -q && git remote add origin "$repo"
	git fetch -q --depth 1 origin "$commit" && git checkout -q FETCH_HEAD
	for p in "$ROOT"/patches/*.patch; do
		echo "   applying $(basename "$p")"
		git apply "$p"
	done
	mkdir -p src/arch/qnx && cp -R "$ROOT"/qnx/arch/. src/arch/qnx/
fi

if [ -z "${CSP_NO_DEPS:-}" ] && [ ! -f "$STAGE/.done-${ARCHS[*]// /-}" ]; then
	"$ROOT/scripts/build-deps.sh" "$STAGE" "${ARCHS[@]}"
	touch "$STAGE/.done-${ARCHS[*]// /-}"
fi

for A in "${ARCHS[@]}"; do
	echo "== libcsp for QNX $A"
	[ -z "${CSP_NO_DEPS:-}" ] && export QNX_STAGE=$STAGE/$A
	cmake -S "$UP" -B "$ROOT/build/qnx-$A" -G Ninja \
		-DCMAKE_TOOLCHAIN_FILE="$ROOT/qnx/cmake/qnx-$A.cmake" \
		-DCSP_BUILD_SAMPLES=ON > "$ROOT/build/cmake-$A.log"
	ninja -C "$ROOT/build/qnx-$A"

	# cspd links libcsp statically and without the optional dependencies,
	# so the binaries need nothing on the target beyond the base system.
	echo "== cspd for QNX $A"
	env -u QNX_STAGE cmake -S "$ROOT/cspd" -B "$ROOT/build/cspd-$A" -G Ninja \
		-DCMAKE_TOOLCHAIN_FILE="$ROOT/qnx/cmake/qnx-$A.cmake" \
		-DCSP_SOURCE_DIR="$UP" > "$ROOT/build/cmake-cspd-$A.log"
	ninja -C "$ROOT/build/cspd-$A"

	# The benchmark needs ZeroMQ, to compare the bus with libcsp's own hub.
	if [ -z "${CSP_NO_DEPS:-}" ]; then
		echo "== benchmark for QNX $A"
		cmake -S "$ROOT/bench" -B "$ROOT/build/bench-$A" -G Ninja \
			-DCMAKE_TOOLCHAIN_FILE="$ROOT/qnx/cmake/qnx-$A.cmake" \
			-DCSP_SOURCE_DIR="$UP" > "$ROOT/build/cmake-bench-$A.log"
		ninja -C "$ROOT/build/bench-$A"
	fi
done
echo "Done. libcsp is in build/qnx-<arch>/, cspd in build/cspd-<arch>/"
