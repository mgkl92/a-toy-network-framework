# a-toy-network-framework

A toy-grade but seriously audited C++17 event-driven network framework
(muduo-inspired), Linux-only, intended to back both game-server and
web-server demos. Learning project, personal use, resume showcase.

Library namespace: `mgkl`. See [ROADMAP.md](ROADMAP.md) for the full design
decisions and milestone plan.

## Layout

- `include/mgkl/` — public headers, all inside `namespace mgkl`, grouped by
  module: `base/`, `reactor/`, `net/`, `codec/`, `http/`, `log/`; include as
  `#include "mgkl/<module>/<header>.h"`
- `src/` — implementation mirroring the same six module directories
  (`libmgkl_core.so`, CMake alias `mgkl::core`)
- `example/` — game demo (framed echo/heartbeat/broadcast) and HTTP/1.1 demo
- `test/` — doctest unit suite (wired into ctest)
- `bench/` — TCP echo benchmark, sendfile fixture, ARQ-vs-KCP UDP benchmark,
  wrk reports, reproducible sanitizer stress script
- `tls/` — `mgkl_tls` (OpenSSL server-side TLS wrapper; public headers in
  `tls/include/mgkl/tls/`, internal session in `tls/src/`), keeps `mgkl_core`
  OpenSSL-free

## Build

```sh
cmake -S . -B build                 # defaults to Debug, -Wall -Wextra
cmake --build build -j
ctest --test-dir build              # unit tests
```

Sanitizers (mutually exclusive):

```sh
cmake -S . -B build-tsan -DENABLE_TSAN=1 && cmake --build build-tsan -j
./bench/tsan_stress.sh tsan         # unit tests + mixed workload + RST storm,
                                    # fails on any sanitizer warning
```

Consuming the library from another CMake project:
`add_subdirectory(a-toy-network-framework)` then
`target_link_libraries(your_app PRIVATE mgkl::core)`. There are deliberately
no install rules.

## Benchmarks

```sh
./build/bench/mgkl_echo_bench server --port 18000 --threads 4 &
./build/bench/mgkl_echo_bench client --port 18000 --conns 200 --size 512 --duration 5 [--short] [--rst]
./build/bench/mgkl_udp_bench --stack both --mode bulk --bytes 4194304
./build/bench/mgkl_udp_bench --stack both --mode ping --pings 200 --drop 100
```

## Code style

C++ follows the Google C++ Style Guide: 2-space indent, 80-column limit,
PascalCase functions/types, snake_case variables/fields (trailing `_` for
class data members, struct fields plain snake_case), `kPascalCase`
constants/enumerators, `#ifndef` header
guards, and `.h`/`.cc` lowercase snake_case filenames. `.clang-format` carries
the clang-format Google preset plus project include grouping.

## Conventions

- Conventional Commits in English; work happens on `feat` branches.
- Invariants: **thread-affinity violations** abort via `LOG_FATAL` (active in
  release); **programmer state invariants** use `assert()` (debug only).
- Code comments are mixed Chinese/English (historical, kept as-is).
- No global-scope leaks: everything in `mgkl`, file-scope constants `static`,
  no `using` in headers. Consumers qualify names or use explicit `using`
  declarations; using-directives are avoided.

## Architecture refactor notes

The `refact` branch hardens the milestone-complete codebase without changing the
public feature set:

- `Codec` uses typed `CodecStatus` and `std::optional` encoding; HTTP framing and
  parsing share one `HttpRequestParser` per connection.
- HTTP transports expose opaque `HttpSession` handles; TLS uses a separate
  `TlsSession` state machine and keeps OpenSSL out of `mgkl_core`.
- `EventLoop` accepts an injected `Poller` and `WallClock`; cross-thread posting
  goes through `EventLoop::Poster` instead of a racy alive flag.
- Setup/validation failures return `Status`/`Ok()` where practical; send paths
  report acceptance; `TcpConnection` applies backpressure by pausing reads at
  the high-water mark, and TLS/ARQ/AsyncLogging have bounded pending queues.
- `Logger` supports independent instances; `AsyncLogging::Flush(bool sync)`
  synchronizes flush/optional fsync.
- Current validation: 83 unit/integration cases (559 assertions), ctest smoke,
  and TSan/ASan/UBSan stress runs.

## Milestone log

### M6 — Web side (feat/m6)

**Problem:** no HTTP layer; the server-side TLS integration shape was still an
open decision.

**Approach:** HTTP/1.1 on top of `Codec`: `HttpCodec` cuts Content-Length
messages (no chunked), `HttpRequest`/`HttpResponse` parse/build, and
`HttpServer` routes requests, preserves pipelining order, keeps connections
alive, and sweeps idle keep-alive sockets via `RunEvery`. `HttpServer` now
takes an `HttpTransport`: plain TCP is the default, while `mgkl_tls` provides
a memory-BIO `TlsConnection` wrapper above `TcpConnection` (server-side
OpenSSL 3.x/4.x, TLS 1.2/1.3, self-signed certs, no ALPN/HTTP2/client).
`mgkl_core` stays OpenSSL-free. wrk data is committed in
`bench/http_wrk_report.md`.

**Data:** 69 unit/integration cases (parser, split/pipelined codec, HTTP/1.1
keep-alive, Connection: close, idle timeout, TLS 1.3 + TLS 1.2 HTTPS requests)
pass under plain, ASan, TSan and UBSan. wrk 4 threads / 128 connections / 5 s:
**40,777 req/s**, avg 3.12 ms, p99 5.67 ms; HTTPS wrk 4 threads / 64
connections: **33,365 req/s**, avg 2.29 ms, p99 14.66 ms.

### M5 — UDP & reliable datagram (feat/m5)

**Problem:** the library had no datagram API and no reliability layer for
lossy links; game traffic was TCP-only.

**Approach:** `DgramEndpoint/Server/Client` with peer-address callbacks;
`ArqSession` single-peer ARQ with a 24-byte big-endian header, seq + cumulative
ACK + 32-bit SACK, a 32-packet sliding window, 1200-byte MTU segmentation,
200 ms RTO with exponential backoff, 3-duplicate-ACK fast retransmit, and
message-level reassembly; deterministic loss-relay tests cover RTO and fast
retransmit separately.

**Data:** 61 unit/integration cases (IPv4/IPv6 datagram echo, empty datagrams,
fragmented/empty messages, 40-packet window fill, RTO and fast retransmit under
a lossy UDP relay) pass under plain, ASan, TSan and UBSan. `mgkl_udp_bench`
on loopback (Debug, 4 MiB bulk, no loss): ARQ 21.1 MiB/s vs vendored KCP
37.6 MiB/s; 200-ping average RTT 0.07 ms vs 0.06 ms. With 1% per-direction
datagram drop (2 MiB): ARQ 16.8 MiB/s vs KCP 24.6 MiB/s; ping average
2.05 ms vs 0.39 ms. Official KCP (MIT) is vendored under `bench/kcp/`.

### M4 — Game side (feat/m4)

**Problem:** TcpServer/TcpClient exposed raw byte streams with no framing or
message types, there was no codec layer to share with the upcoming HTTP work,
and no in-repo demo of heartbeat timeouts or periodic fanout.

**Approach:** abstract `Codec` (`Decode(Buffer&)` + `Encode`) with a
`CodecMessage{msgId, payload}`; `LengthPrefixedCodec` framing (magic "MGKL",
version, msgId, length, all big-endian, 16 MiB payload cap); the `testserver`
example grows three tiers on one framed connection: echo, heartbeat timeout
kick via `RunEvery`, and periodic broadcast fanout via `RunEvery`, plus a
matching demo client (`--idle` with `--duration` above the server timeout
exercises the kick).

**Data:** 53 unit/integration cases (codec header layout, byte-split and
multi-frame decoding, bad magic/version/oversize rejection) pass under plain,
ASan, TSan and UBSan; demo verified end-to-end (echo, heartbeat ack, broadcast,
idle kick).

### M3 — Core capabilities (feat/m3)

**Problem:** no timers (heartbeat/keep-alive impossible), synchronous
stdout-only logging flooding per event, no signal path for graceful shutdown,
server-side only (no outbound connections for clients/tools/benchmarks).

**Approach:** hierarchical time wheel (3x64 @100ms + overflow list + dynamic
NextDelay repeats) driven by a per-loop timerfd and exposed as
`RunAfter/RunEvery/RunAt/cancel` plus wall-clock
`runDailyAt/WeeklyAt/MonthlyAt/YearlyAt` (mktime, DST-safe recompute);
`AsyncLogging` double-buffer writer thread with `LogFile` size+daily roll
(daily roll is the wheel's first consumer) and Logger threshold/pluggable-sink
rework; `SignalSource` via signalfd into the epoll set (self-pipe not needed,
Linux-only pays off); `Connector`/`TcpClient` with nonblocking connect,
timer-based retry, threaded `getaddrinfo`, and `TcpServer::listenAddress()`
for ephemeral ports.

**Data:** 45 unit/integration cases (wheel exactness incl. 64x boundary ticks/cascades/overflow,
timerfd wall-clock scaling, per-thread signal-mask restore,
wall-clock pure functions, no-loss async log 4x2500 lines, E2E client/server
echo, retry-until-up) pass under plain, ASan, TSan and UBSan; `tsan_stress.sh`
PASS across all captured streams. Echo bench after client cleanup:
**105k req/s** @50 conns (measured wall clock), p50 0.4µs p99 2.4µs.
`-Werror` now on by default (`-DENABLE_WERROR=OFF` to relax).

### M2 — Engineering & dual-stack address (feat/m2)

**Problem:** no tests/sanitizers in-tree (M1's TSan evidence was a throwaway
fixture), IPv4-only addresses, global-namespace pollution, review carry-overs
(duplicated errno checks, fd-guard type misuse, write-only logger state).

**Approach:** CMake reorg (`mgkl::core`, mutually-exclusive ASan/UBSan/TSan
options, ctest), vendored doctest + 18-case unit suite, `AnyAddress`
(sockaddr_storage, v4/v6, `getnameinfo`) across the whole stack,
`namespace mgkl` + leak purge, `isRetryableErrno`/`ScopedFd`/`FileSendTask`
refactors, repo-committed bench tools and `tsan_stress.sh`.

**Data:** `tsan_stress.sh` passes from a clean tree with **0 warnings across
all captured sanitizer streams** (unit tests, fileserver fixture — sendfile /
backpressure / BYE / RST mixed rounds — plus the 24-conn echo storm server and
client logs). Echo bench, Debug build, loopback: **172.6k req/s**,
p50 0.9µs / p99 3.7µs @200 conns.

### M1 — Kernel bug fixes (feat/m1)

**Problem:** the imported baseline had crash-class defects: writes on closed
peers killed the process (SIGPIPE), `send()` passed a dangling `const char*`
across threads, poll errors spun, `quit()` could be swallowed, the poller
factory could return null, `LOG_FATAL` didn't terminate, and `channels_`
accumulated dangling `Channel*` entries.

**Approach:** three fix commits — crashes (`MSG_NOSIGNAL`/`SIG_IGN` belt,
payload copy + `shared_from_this` pinning, abort-on-FATAL, null-safe join),
lifecycle logic (write-drain state machine, `SendFile` fd ownership via
`ScopedFd` with deferred continuation instead of busy re-queue, error paths now
tear down, EPOLL_CTL_DEL erases poller entries), thread affinity
(`assertInLoopThread` across Channel/TcpConnection/TcpServer, `localtime_r`,
atomic log level).

**Evidence:** mixed concurrent workload (file sends, backpressured big sends,
abrupt RST closes — 24 connections over 3 rounds) under ThreadSanitizer:
**0 warnings**, server alive, sendfile output byte-verified, echo intact.
Note: the M1 run used a throwaway fixture; the reproducible harness shipped in
M2 (`bench/tsan_stress.sh`) now passes against the same tree.
