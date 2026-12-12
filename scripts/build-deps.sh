#!/bin/bash
# Builds the three optional libcsp dependencies for QNX 8.0 into a staging
# directory: check (unit tests), libyaml (YAML configuration) and libzmq
# (ZeroMQ interface). None of them ships in the SDK.
#
#   scripts/build-deps.sh <stage-dir> [arch ...]      arch: x86_64 aarch64le
#
# check and libyaml use the recipes from https://github.com/qnx-ports/build-files.
# libzmq's own QNX recipe (build_qnx) links libbsd, which QNX 8.0 does not have, so libzmq
# is built directly with CMake.
set -euo pipefail

: "${QNX_TARGET:?source qnxsdp-env.sh first}"
ROOT=$(cd "$(dirname "$0")/.." && pwd)
STAGE=$(mkdir -p "$1" && cd "$1" && pwd); shift
ARCHS=("${@:-x86_64}")
SRC=$ROOT/build/deps
JOBS=$(nproc)
mkdir -p "$SRC" && cd "$SRC"

clone() { [ -d "$2" ] || git clone -q --depth 1 ${3:+--branch "$3"} "$1" "$2"; }
clone https://github.com/qnx-ports/build-files build-files
clone https://github.com/qnx-ports/check check
clone https://github.com/qnx-ports/libyaml libyaml
clone https://github.com/zeromq/libzmq libzmq v4.3.5

echo "== check (qnx-ports recipe)"
make -C build-files/ports/check install JLEVEL="$JOBS" \
	USE_INSTALL_ROOT=true INSTALL_ROOT_nto="$STAGE" > check.log 2>&1

echo "== libyaml (qnx-ports recipe)"
QNX_PROJECT_ROOT="$SRC/libyaml" make -C build-files/ports/libyaml install -j"$JOBS" \
	USE_INSTALL_ROOT=true INSTALL_ROOT_nto="$STAGE" > libyaml.log 2>&1

for A in "${ARCHS[@]}"; do
	echo "== libzmq 4.3.5 ($A)"
	cmake -S libzmq -B "libzmq/build-$A" -G Ninja \
		-DCMAKE_TOOLCHAIN_FILE="$ROOT/qnx/cmake/qnx-$A.cmake" \
		-DCMAKE_INSTALL_PREFIX=/usr/local -DCMAKE_BUILD_TYPE=Release \
		-DBUILD_TESTS=OFF -DZMQ_BUILD_TESTS=OFF -DBUILD_STATIC=OFF \
		-DWITH_LIBBSD=OFF -DWITH_PERF_TOOL=OFF -DWITH_DOCS=OFF \
		-DENABLE_DRAFTS=OFF -DENABLE_CURVE=OFF \
		-DCMAKE_C_FLAGS=-D_QNX_SOURCE -DCMAKE_CXX_FLAGS=-D_QNX_SOURCE \
		-DCMAKE_C_STANDARD_LIBRARIES=-lsocket \
		-DCMAKE_CXX_STANDARD_LIBRARIES=-lsocket > "libzmq-$A.log" 2>&1
	ninja -C "libzmq/build-$A" >> "libzmq-$A.log" 2>&1
	DESTDIR="$STAGE/$A" ninja -C "libzmq/build-$A" install >> "libzmq-$A.log" 2>&1

	# The libyaml recipe installs its header outside the per architecture
	# tree and ships no pkg-config file. Add both so libcsp can find it.
	mkdir -p "$STAGE/$A/usr/local/include" "$STAGE/$A/usr/local/lib/pkgconfig"
	cp "$STAGE/usr/local/include/yaml.h" "$STAGE/$A/usr/local/include/"
	cat > "$STAGE/$A/usr/local/lib/pkgconfig/yaml-0.1.pc" <<PC
prefix=/usr/local
includedir=\${prefix}/include
libdir=\${prefix}/lib

Name: LibYAML
Description: Library to parse and emit YAML
Version: 0.2.5
Cflags: -I\${includedir}
Libs: -L\${libdir} -lyaml
PC
done
echo "Dependencies staged in $STAGE"
