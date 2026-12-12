#!/bin/bash
# Copies the QNX build to a running QNX 8.0 target and runs the upstream unit
# tests and loopback examples there, saving one log per program.
#
#   scripts/run-on-target.sh <user@host> [arch] [log-dir]
#
# Needs key based SSH access to the target.
# shellcheck disable=SC2029  # commands are meant to expand here and run there
set -euo pipefail

T=${1:?usage: run-on-target.sh <user@host> [arch] [log-dir]}
A=${2:-x86_64}
ROOT=$(cd "$(dirname "$0")/.." && pwd)
OUT=${3:-$ROOT/results/qnx-$A}
B=$ROOT/build/qnx-$A
L=$ROOT/build/stage/$A/usr/local/lib
mkdir -p "$OUT"

ssh "$T" 'rm -rf csp-test && mkdir -p csp-test/lib'
scp -q "$L"/libcheck.so.0 "$L"/libzmq.so.5 "$L"/libyaml.so "$T":csp-test/lib/
scp -q "$B"/unittests/csp_tests "$B"/examples/csp_arch "$B"/examples/csp_server_client \
	"$B"/examples/csp_sfp_server_client \
	"$B"/samples/posix/simple-sfp-send-recv/simple-sfp-send-recv "$T":csp-test/

fail=0
run() {
	local name=$1; shift
	ssh "$T" "cd csp-test && export LD_LIBRARY_PATH=\$PWD/lib && { uname -a; echo; echo '\$ $*'; $* 2>&1; echo \"exit status: \$?\"; }" > "$OUT/$name.log"
	local st; st=$(tail -1 "$OUT/$name.log")
	echo "$name: $st"
	[ "$st" = "exit status: 0" ] || fail=1
}
run csp_tests ./csp_tests
run csp_arch ./csp_arch
run csp_server_client ./csp_server_client -T 5
run csp_sfp_server_client ./csp_sfp_server_client
ssh "$T" 'head -c 20000 /dev/urandom > csp-test/blob'
run simple-sfp-send-recv "./simple-sfp-send-recv blob blob.out && cmp blob blob.out"
exit $fail
