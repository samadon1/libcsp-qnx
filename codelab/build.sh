#!/bin/bash
# Builds the codelab programs for QNX 8.0.   source ~/qnx800/qnxsdp-env.sh first.
#   ./build.sh [x86_64|aarch64le]
set -e
A=${1:-x86_64}
cd "$(dirname "$0")"
for f in step1 step2 step3 mbus; do
	qcc "-Vgcc_nto$A" -Wall -Wextra -o "$f" "$f.c"
done
echo "built: step1 step2 step3 mbus (for $A)"
