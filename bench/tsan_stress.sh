#!/usr/bin/env bash
# Reproducible sanitizer acceptance run: unit tests + mixed concurrent
# workload (echo, sendfile, 4MB backpressure, graceful shutdown, RST closes)
# under a sanitizer build. EVERY sanitizer output stream (unit tests, both
# servers, bench client) is captured into one log and grepped; exit is
# non-zero on any warning.
#
# usage: bench/tsan_stress.sh [asan|ubsan|tsan]   (default: tsan)
set -euo pipefail

SAN="${1:-tsan}"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="${ROOT}/build-stress-${SAN}"
LOG="$(mktemp)"
trap 'kill $(jobs -p) 2>/dev/null || true; rm -f "$LOG"' EXIT

OPTS=()
case "$SAN" in
    tsan) OPTS+=(-DENABLE_TSAN=1) ;;
    asan) OPTS+=(-DENABLE_ASAN=1) ;;
    ubsan) OPTS+=(-DENABLE_UBSAN=1) ;;
    *) echo "unknown sanitizer: $SAN" >&2; exit 2 ;;
esac

wait_port() {
    for _ in $(seq 100); do
        (exec 3<>"/dev/tcp/127.0.0.1/$1") 2>/dev/null && return 0
        sleep 0.1
    done
    return 1
}

echo "==> configure+build (${SAN})"
cmake -S "$ROOT" -B "$BUILD" "${OPTS[@]}" >/dev/null
cmake --build "$BUILD" -j"$(nproc)" >/dev/null

echo "==> unit tests"
"$BUILD/test/mgkl_tests" 2>>"$LOG" >/dev/null

echo "==> mixed concurrent workload"
"$BUILD/bench/mgkl_fileserver" 18081 >>"$LOG" 2>&1 &
SRV=$!
wait_port 18081 || { echo "fileserver failed to start" >&2; exit 1; }

for round in 1 2 3; do
    PIDS=()
    for i in 1 2 3 4; do
        # sendfile integrity
        python3 - "$i" <<'PY' &
import socket, sys
def fetch(msg, n, validate=None):
    s = socket.create_connection(("127.0.0.1", 18081), timeout=10)
    s.sendall(msg)
    got = b""
    while len(got) < n:
        b = s.recv(65536)
        if not b:
            break
        got += b
    s.close()
    if validate:
        assert validate(got), f"bad payload {len(got)}"
    return got

if sys.argv[1] == "1":
    fetch(b"SEND", 1 << 20,
          lambda d: all(d[i] == (i * 31 + 7) % 251 for i in range(0, len(d), 17)))
elif sys.argv[1] == "2":
    fetch(b"BIG", 1, None)          # partial read then abrupt close
elif sys.argv[1] == "3":
    fetch(b"BYE", 0, None)          # graceful server shutdown path
else:
    fetch(b"echo-me", 7, lambda d: d == b"echo-me")
PY
        PIDS+=($!)
    done
    wait "${PIDS[@]}"
done

"$BUILD/bench/mgkl_echo_bench" server --port 18090 --threads 2 >>"$LOG" 2>&1 &
BSRV=$!
wait_port 18090 || { echo "bench server failed to start" >&2; exit 1; }
"$BUILD/bench/mgkl_echo_bench" client --port 18090 --conns 24 --size 256 --duration 3 --rst >>"$LOG" 2>&1
kill "$BSRV" 2>/dev/null || true
kill "$SRV" 2>/dev/null || true

sleep 1
echo "==> sanitizer report"
if grep -qE "WARNING: ThreadSanitizer|ERROR: AddressSanitizer|runtime error:" "$LOG"; then
    grep -E "WARNING: ThreadSanitizer|ERROR: AddressSanitizer|runtime error:" "$LOG" | sort | uniq -c
    echo "STRESS: FAIL (${SAN})"
    exit 1
fi
echo "STRESS: PASS (${SAN}: all captured streams warning-free)"
