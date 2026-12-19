# Roadmap

A general-purpose, event-driven C++ network framework (muduo-inspired), strong enough
to back both a game server and a web server. Positioning: learning project, personal
use for small services/games, and a resume-grade demo of kernel + protocol work.

## Locked decisions

- **Platform**: Linux only (epoll, signalfd, eventfd). No portability layer.
- **Language**: C++17 (C++20 only if the optional coroutine stretch goal is ever picked up).
- **Identity**: everything moves into namespace `mgkl`; public headers are grouped by
  module under `include/mgkl/{base,reactor,net,codec,http,log}/` (TLS headers in
  `tls/include/mgkl/tls/`); consumers use `add_subdirectory` / FetchContent — no
  install/export rules.
- **License**: BSD-3-Clause (muduo-aligned, compatible with KCP's ISC when vendored for benchmarks).
- **Conventions**: feature branches named `feat/m1`, `feat/m2`, ...; English Conventional Commits,
  no CI for now. Each milestone carries a short "problem → approach → data" note in the README.
- **Verification**: doctest unit tests, real-timer tests (no virtual clock),
  CMake options for ASan/TSan/UBSan. TSan first-class: thread safety is the library's premise.
- **Warning policy**: `-Wall -Wextra` from M2, `-Werror` tightened per milestone.

## Milestones

### M1 — Kernel bug fixes (fixes before features)

- SIGPIPE immunity: `MSG_NOSIGNAL` on all `send`/`writev` paths; `TcpServer::start()`
  ignores SIGPIPE once as belt for the `sendfile(2)` path only (sendfile has no MSG flag).
- `TcpConnection::send()`: copy caller's string (muduo semantics), no dangling `const char*`
  captured across threads; consistent `shared_from_this()` keep-alive.
- Missing `return` after disconnected check in `sendInLoop`; `sendFileInLoop` unconditional
  self-requeue busy-spin; `handleWrite`/`handleError` never closing on failure.
- `EventLoop::quit()` before `loop()` being swallowed; functors dropped on exit.
- `DefaultPoller` null-poller path; `LOG_FATAL` not aborting; `EPollPoller::channels_`
  never erased (dangling `Channel*` per closed connection).
- `TcpServer::setThreadNum` member shadowing; `~TcpServer` racing `newConnection`;
  `Acceptor` ignoring `reuseport` option; single `accept` per EPOLLIN event.
- Thread-safety audit (`Channel` fields, `connections_`, `Logger::logLevel_`, `localtime`)
  with TSan as the acceptance gate.

### M2 — Engineering & address abstraction

- Tests + sanitizers wired into CMake; TCP echo benchmark tool (client/server, p50/p99,
  long/short connections) lands **here** — it is M1/M2's acceptance harness and doubles
  as the library's first dogfooding consumer. The M1 TSan evidence must become
  reproducible from the repo via this harness + `-DENABLE_TSAN=ON`.
- Carry-over refactor items from the M1 review: shared retryable-errno helper
  (`isRetryableErrno`), one mechanism for internal invariants (assert vs LOG_FATAL),
  drop write-only `Logger::logLevel_` / unused `EventLoop::isLooping`, bundle
  `(file, offset, count)` clump into a FileSendTask type, revisit Socket-as-generic-fd
  guard in `sendFile`.
- From the M2 review (low priority): bench client hygiene — rename shadowing
  `recv` vector, size_t payload option, replace `goto reset` with helper,
  measured elapsed for throughput, check fcntl/epoll_ctl returns.
- `InetAddress` → `AnyAddress` (`sockaddr_storage`, IPv4/IPv6 dual stack, getnameinfo);
  full call-site update through Socket/Acceptor/Connector/callbacks.
- Namespace `mgkl`; remove global `using` leakage from headers; CMake target reorg;
  BSD-3-Clause LICENSE; README rewrite.

### M3 — Core capabilities

- **Timer: hierarchical time wheel** — 3 levels x 64 slots @ 100 ms tick (span 64^3 x 0.1s ~ 7.28 h),
  overflow list for beyond-span timers, per-loop periodic timerfd as tick driver.
  `EventLoop` facade: `runAfter / runEvery / runAt(Timestamp) / cancel(TimerId)`;
  wall-clock recurrences (`runDailyAt / runWeeklyAt / runMonthlyAt / runYearlyAt`) computed
  via `mktime` (system local timezone, DST gaps documented), chained as one-shots.
- **Async logging**: dedicated double-buffer thread; rotation by size (256 MB) **and**
  by day — daily rotation is the wheel's first in-repo consumer.
- **Signals**: `signalfd`-based graceful shutdown wired into `EventLoop` as a `Channel`.
- **TcpClient / Connector**: blocking-free outbound connect; `getaddrinfo` in connector
  thread; retry/timeout; IPv6 aware.

### M4 — Game side (first Codec consumer)

- `Codec` abstract base (muduo `decode(Buffer&)` contract) shared by game and HTTP.
- Length-prefix framing: magic + version + msgId + length, big-endian.
- Demo in three tiers, growing in one example: echo → heartbeat timeout kick (wheel) →
  periodic broadcast to all connections (fanout stress via `runEvery`).

### M5 — UDP & reliable datagram

- Raw datagram primitives first: `DgramServer / DgramClient` with peer-address callbacks.
- In-house simplified ARQ: seq/ACK/SACK, RTO retransmit, fast retransmit, sliding window,
  MTU segmentation. **No** congestion control, FEC, stream mode; **not** wire-compatible
  with KCP.
- Official KCP vendored under `bench/` purely as a baseline: latency/throughput comparison
  of both ARQ stacks over the same EventLoop.

### M6 — Web side

- HTTP/1.1 server built on the `Codec` layer (pipelining, keep-alive via wheel timers);
  wrk-based report committed with data.
- TLS: OpenSSL 3.x, **server side only**, TLS 1.2/1.3, self-signed certs. Integration shape
  (SSL-as-transport inside `TcpConnection` vs channel wrapper) is an open decision made at
  phase start. No HTTP/2, no ALPN, no TLS client.

### M7 — Stretch (explicitly not scheduled)

- Coroutines for sync-style handlers; io_uring poller backend.

## Explicitly out of scope

TLS client, HTTP/2, ALPN, QUIC, congestion control, FEC, KCP wire compatibility,
install/export, CI, virtual clock for tests, cross-timezone scheduling (tz library),
select/poll/kqueue backends, UDP broadcast/multicast beyond what demos need.
