# Linux baseline

Upstream libcsp at the pinned commit, built and run unmodified on Ubuntu 24.04 x86_64 (12 December 2026).
This is the reference the QNX results are compared against.

- `unittests/csp_tests`: 18 checks, 0 failures, 0 errors (`csp_tests.log`)
- `examples/csp_server_client -T 5`: server received 23 packets, pings answered
- `examples/csp_arch`: clock, queue and semaphore checks ran to completion
