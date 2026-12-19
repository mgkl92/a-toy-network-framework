// M5 baseline: the in-house ARQ vs official KCP, same EventLoop + UDP path.
//
//   ./mgkl_udp_bench --stack arq|kcp|both --mode bulk|ping
//                    [--bytes N] [--chunk N] [--pings N] [--drop N]
//
// --drop N drops every Nth datagram in each direction (N=0 disables).
// bulk reports transfer time and throughput; ping reports min/avg RTT.

#include <sys/timerfd.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <memory>
#include <string>
#include <utility>

#include "ikcp.h"

#include "mgkl/base/any_address.h"
#include "mgkl/base/timestamp.h"
#include "mgkl/log/logger.h"
#include "mgkl/net/arq_session.h"
#include "mgkl/net/dgram_endpoint.h"
#include "mgkl/net/dgram_server.h"
#include "mgkl/reactor/channel.h"
#include "mgkl/reactor/event_loop.h"

using mgkl::AnyAddress;
using mgkl::ArqSession;
using mgkl::Channel;
using mgkl::DgramEndpoint;
using mgkl::DgramServer;
using mgkl::EventLoop;
using mgkl::Logger;
using mgkl::Timestamp;

namespace {

using Clock = std::chrono::steady_clock;

constexpr size_t kPingSize = 64;
constexpr uint32_t kKcpConv = 0x4D4B4350;  // "MKCP"

enum class Mode {
  kBulk,
  kPing,
};

struct Options {
  std::string stack = "both";
  Mode mode = Mode::kBulk;
  size_t bytes = 4 * 1024 * 1024;
  size_t chunk = 4096;
  int pings = 20;
  int drop = 0;
  double timeout_sec = 60.0;
};

struct Result {
  bool ok = false;
  double elapsed_ms = 0.0;
  double mib_per_sec = 0.0;
  double min_rtt_ms = 0.0;
  double avg_rtt_ms = 0.0;
  uint64_t retransmits = 0;
  uint64_t packets_sent = 0;
  uint64_t fast_retransmits = 0;
  uint64_t rto_fires = 0;
  size_t delivered = 0;
};

double MsSince(Clock::time_point start) {
  return std::chrono::duration<double, std::milli>(Clock::now() - start)
      .count();
}

uint32_t IclockMs() {
  return static_cast<uint32_t>(
      std::chrono::duration_cast<std::chrono::milliseconds>(
          Clock::now().time_since_epoch())
          .count());
}

std::string MakeChunk(size_t size) {
  std::string chunk(size, '\0');

  for (size_t i = 0; i < size; ++i) {
    chunk[i] = static_cast<char>('a' + (i % 26));
  }

  return chunk;
}

// 单向/双向丢包 relay：首个来源视为 client，另一个来源视为 server
class Relay {
 public:
  Relay(EventLoop* loop, const AnyAddress& server_addr, int drop_every)
      : server_addr_(server_addr),
        drop_every_(drop_every),
        endpoint_(loop, AnyAddress(0, "127.0.0.1"), "bench-relay") {
    endpoint_.SetMessageCallback([this](const AnyAddress& from,
                                        const char* data, size_t len,
                                        Timestamp) {
      if (!have_client_ || from.ToIpPort() == client_addr_.ToIpPort()) {
        client_addr_ = from;
        have_client_ = true;

        if (drop_every_ > 0 && ++client_datagrams_ % drop_every_ == 0) {
          return;
        }

        endpoint_.SendTo(server_addr_, data, len);
      } else {
        if (drop_every_ > 0 && ++server_datagrams_ % drop_every_ == 0) {
          return;
        }

        endpoint_.SendTo(client_addr_, data, len);
      }
    });
    endpoint_.Start();
  }

  const AnyAddress& Address() const { return endpoint_.LocalAddress(); }

 private:
  AnyAddress server_addr_;
  int drop_every_;
  AnyAddress client_addr_;
  bool have_client_ = false;
  int client_datagrams_ = 0;
  int server_datagrams_ = 0;
  DgramServer endpoint_;
};

int KcpOutput(const char* data, int len, ikcpcb*, void* user);

struct KcpSide {
  DgramEndpoint* endpoint = nullptr;
  ikcpcb* kcp = nullptr;
  AnyAddress peer;
  bool peer_set = false;
  std::function<void(const char*, size_t)> on_data;

  ~KcpSide() {
    if (kcp) {
      ikcp_release(kcp);
    }
  }
};

int KcpOutput(const char* data, int len, ikcpcb*, void* user) {
  auto* side = static_cast<KcpSide*>(user);

  if (!side->peer_set) {
    return 0;
  }

  side->endpoint->SendTo(side->peer, data, static_cast<size_t>(len));
  return 0;
}

ikcpcb* MakeKcp(KcpSide& side) {
  ikcpcb* kcp = ikcp_create(kKcpConv, &side);

  if (!kcp) {
    std::fprintf(stderr, "ikcp_create failed\n");
    std::exit(1);
  }

  ikcp_setoutput(kcp, KcpOutput);
  ikcp_nodelay(kcp, 1, 10, 2, 1);  // no congestion control, fast resend
  ikcp_wndsize(kcp, 32, 32);
  ikcp_setmtu(kcp, 1200);
  return kcp;
}

void KcpSend(KcpSide& side, const char* data, size_t len) {
  if (ikcp_send(side.kcp, data, static_cast<int>(len)) < 0) {
    std::fprintf(stderr, "ikcp_send failed (%zu bytes)\n", len);
    std::exit(1);
  }

  ikcp_flush(side.kcp);
}

void KcpInput(KcpSide& side, const AnyAddress& from, const char* data,
              size_t len) {
  if (!side.peer_set) {
    side.peer = from;
    side.peer_set = true;
  } else if (from.ToIpPort() != side.peer.ToIpPort()) {
    return;
  }

  if (ikcp_input(side.kcp, data, static_cast<long>(len)) < 0) {
    return;
  }

  ikcp_flush(side.kcp);

  char buf[65536];

  for (;;) {
    int n = ikcp_recv(side.kcp, buf, sizeof(buf));

    if (n <= 0) {
      break;
    }

    side.on_data(buf, static_cast<size_t>(n));
  }
}

class KcpTicker {
 public:
  KcpTicker(EventLoop* loop, std::function<void()> cb, int interval_ms)
      : cb_(std::move(cb)),
        fd_(::timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC)) {
    if (fd_ < 0) {
      std::perror("timerfd_create");
      std::exit(1);
    }

    channel_.reset(new Channel(loop, fd_));
    channel_->SetReadCallback([this](Timestamp) {
      uint64_t expirations = 0;

      while (::read(fd_, &expirations, sizeof(expirations)) > 0) {
      }

      cb_();
    });

    itimerspec its;
    its.it_interval.tv_sec = 0;
    its.it_interval.tv_nsec = static_cast<long>(interval_ms) * 1000000L;
    its.it_value = its.it_interval;

    if (::timerfd_settime(fd_, 0, &its, nullptr) < 0) {
      std::perror("timerfd_settime");
      std::exit(1);
    }

    channel_->EnableReading();
  }

  ~KcpTicker() {
    channel_->DisableAll();
    channel_->Remove();
    ::close(fd_);
  }

 private:
  std::function<void()> cb_;
  int fd_;
  std::unique_ptr<Channel> channel_;
};

Result RunArq(const Options& opts) {
  Result result;
  EventLoop loop;

  ArqSession server(&loop, AnyAddress(0, "127.0.0.1"), "bench-arq-srv");
  ArqSession client(&loop, AnyAddress(0, "127.0.0.1"), "bench-arq-cli");
  std::unique_ptr<Relay> relay;
  AnyAddress target;

  size_t received = 0;
  int pings_done = 0;
  double rtt_sum = 0.0;
  double rtt_min = 1e9;
  bool finished = false;
  Clock::time_point start = Clock::now();
  Clock::time_point ping_sent = start;

  auto finish = [&](bool ok) {
    if (finished) {
      return;
    }

    finished = true;
    result.ok = ok;
    result.elapsed_ms = MsSince(start);
    const ArqSession::Stats stats = client.stats();
    result.retransmits = stats.packets_retransmitted;
    result.packets_sent = stats.packets_sent;
    result.fast_retransmits = stats.fast_retransmits;
    result.rto_fires = stats.rto_fires;

    if (opts.mode == Mode::kBulk) {
      result.delivered = received;
      result.mib_per_sec = (static_cast<double>(received) / (1024.0 * 1024.0)) /
                           (result.elapsed_ms / 1000.0);
    } else {
      result.delivered = static_cast<size_t>(pings_done) * kPingSize;
      result.min_rtt_ms = pings_done > 0 ? rtt_min : 0.0;
      result.avg_rtt_ms = pings_done > 0 ? rtt_sum / pings_done : 0.0;
    }

    loop.Quit();
  };

  if (opts.drop > 0) {
    relay.reset(new Relay(&loop, server.LocalAddress(), opts.drop));
    target = relay->Address();
  } else {
    target = server.LocalAddress();
  }

  if (opts.mode == Mode::kBulk) {
    server.SetMessageCallback([&](const std::string& message) {
      received += message.size();

      if (received >= opts.bytes) {
        finish(true);
      }
    });
  } else {
    server.SetMessageCallback(
        [&](const std::string& message) { server.Send(message); });

    client.SetMessageCallback([&](const std::string&) {
      const double rtt = MsSince(ping_sent);
      rtt_sum += rtt;
      rtt_min = std::min(rtt_min, rtt);
      ++pings_done;

      if (pings_done >= opts.pings) {
        finish(true);
      } else {
        ping_sent = Clock::now();
        client.Send(std::string(kPingSize, 'p'));
      }
    });
  }

  client.Connect(target);
  start = Clock::now();

  if (opts.mode == Mode::kBulk) {
    for (size_t offset = 0; offset < opts.bytes; offset += opts.chunk) {
      const size_t size = std::min(opts.chunk, opts.bytes - offset);
      client.Send(MakeChunk(size));
    }
  } else {
    ping_sent = Clock::now();
    client.Send(std::string(kPingSize, 'p'));
  }

  loop.RunAfter(opts.timeout_sec, [&loop]() { loop.Quit(); });
  loop.Loop();

  if (!finished) {
    result.elapsed_ms = MsSince(start);
    const ArqSession::Stats stats = client.stats();
    result.retransmits = stats.packets_retransmitted;
    result.packets_sent = stats.packets_sent;
    result.fast_retransmits = stats.fast_retransmits;
    result.rto_fires = stats.rto_fires;
    result.delivered = received;
  }

  return result;
}

Result RunKcp(const Options& opts) {
  Result result;
  EventLoop loop;

  DgramEndpoint server_endpoint(&loop, AnyAddress(0, "127.0.0.1"),
                                "bench-kcp-srv");
  DgramEndpoint client_endpoint(&loop, AnyAddress(0, "127.0.0.1"),
                                "bench-kcp-cli");
  std::unique_ptr<Relay> relay;
  AnyAddress target;

  KcpSide server_side;
  KcpSide client_side;
  server_side.endpoint = &server_endpoint;
  client_side.endpoint = &client_endpoint;
  server_side.kcp = MakeKcp(server_side);
  client_side.kcp = MakeKcp(client_side);

  size_t received = 0;
  int pings_done = 0;
  double rtt_sum = 0.0;
  double rtt_min = 1e9;
  std::string ping_buffer;
  bool finished = false;
  Clock::time_point start = Clock::now();
  Clock::time_point ping_sent = start;

  auto finish = [&](bool ok) {
    if (finished) {
      return;
    }

    finished = true;
    result.ok = ok;
    result.elapsed_ms = MsSince(start);
    result.retransmits = client_side.kcp->xmit;

    if (opts.mode == Mode::kBulk) {
      result.delivered = received;
      result.mib_per_sec = (static_cast<double>(received) / (1024.0 * 1024.0)) /
                           (result.elapsed_ms / 1000.0);
    } else {
      result.delivered = static_cast<size_t>(pings_done) * kPingSize;
      result.min_rtt_ms = pings_done > 0 ? rtt_min : 0.0;
      result.avg_rtt_ms = pings_done > 0 ? rtt_sum / pings_done : 0.0;
    }

    loop.Quit();
  };

  if (opts.drop > 0) {
    relay.reset(new Relay(&loop, server_endpoint.LocalAddress(), opts.drop));
    target = relay->Address();
  } else {
    target = server_endpoint.LocalAddress();
  }

  server_side.on_data = [&](const char* data, size_t len) {
    if (opts.mode == Mode::kBulk) {
      received += len;

      if (received >= opts.bytes) {
        finish(true);
      }
    } else {
      KcpSend(server_side, data, len);
    }
  };

  client_side.on_data = [&](const char* data, size_t len) {
    if (opts.mode != Mode::kPing) {
      return;
    }

    ping_buffer.append(data, len);

    while (ping_buffer.size() >= kPingSize) {
      const double rtt = MsSince(ping_sent);
      rtt_sum += rtt;
      rtt_min = std::min(rtt_min, rtt);
      ++pings_done;
      ping_buffer.erase(0, kPingSize);

      if (pings_done >= opts.pings) {
        finish(true);
        return;
      }

      ping_sent = Clock::now();
      const std::string ping(kPingSize, 'p');
      KcpSend(client_side, ping.data(), ping.size());
    }
  };

  server_endpoint.SetMessageCallback(
      [&](const AnyAddress& from, const char* data, size_t len, Timestamp) {
        KcpInput(server_side, from, data, len);
      });
  client_endpoint.SetMessageCallback(
      [&](const AnyAddress& from, const char* data, size_t len, Timestamp) {
        KcpInput(client_side, from, data, len);
      });

  server_endpoint.Start();
  client_endpoint.Start();

  client_side.peer = target;
  client_side.peer_set = true;

  KcpTicker ticker(
      &loop,
      [&]() {
        const uint32_t now = IclockMs();
        ikcp_update(server_side.kcp, now);
        ikcp_update(client_side.kcp, now);
      },
      5);

  start = Clock::now();

  if (opts.mode == Mode::kBulk) {
    for (size_t offset = 0; offset < opts.bytes; offset += opts.chunk) {
      const size_t size = std::min(opts.chunk, opts.bytes - offset);
      const std::string chunk = MakeChunk(size);
      KcpSend(client_side, chunk.data(), chunk.size());
    }
  } else {
    ping_sent = Clock::now();
    const std::string ping(kPingSize, 'p');
    KcpSend(client_side, ping.data(), ping.size());
  }

  loop.RunAfter(opts.timeout_sec, [&loop]() { loop.Quit(); });
  loop.Loop();

  if (!finished) {
    result.elapsed_ms = MsSince(start);
    result.retransmits = client_side.kcp->xmit;
    result.delivered = received;
  }

  return result;
}

bool PrintResult(const char* stack, const Options& opts, const Result& result) {
  if (opts.mode == Mode::kBulk) {
    std::printf(
        "%-3s bulk bytes=%zu chunk=%zu drop=%d elapsed=%.2fms "
        "throughput=%.2fMiB/s delivered=%zu retrans=%llu",
        stack, opts.bytes, opts.chunk, opts.drop, result.elapsed_ms,
        result.mib_per_sec, result.delivered,
        static_cast<unsigned long long>(result.retransmits));

    if (std::string(stack) == "arq") {
      std::printf(" sends=%llu fast=%llu rto=%llu",
                  static_cast<unsigned long long>(result.packets_sent),
                  static_cast<unsigned long long>(result.fast_retransmits),
                  static_cast<unsigned long long>(result.rto_fires));
    }

    std::printf("\n");
  } else {
    std::printf(
        "%-3s ping pings=%d drop=%d elapsed=%.2fms min_rtt=%.2fms "
        "avg_rtt=%.2fms delivered=%zu retrans=%llu",
        stack, opts.pings, opts.drop, result.elapsed_ms, result.min_rtt_ms,
        result.avg_rtt_ms, result.delivered,
        static_cast<unsigned long long>(result.retransmits));

    if (std::string(stack) == "arq") {
      std::printf(" fast=%llu rto=%llu",
                  static_cast<unsigned long long>(result.fast_retransmits),
                  static_cast<unsigned long long>(result.rto_fires));
    }

    std::printf("\n");
  }

  if (!result.ok) {
    std::printf("%-3s FAILED (timeout)\n", stack);
  }

  return result.ok;
}

bool ParseSize(const char* text, size_t& out) {
  if (!text || !*text) {
    return false;
  }

  char* end = nullptr;
  errno = 0;
  unsigned long long value = std::strtoull(text, &end, 10);

  if (errno != 0 || !end || *end != '\0') {
    return false;
  }

  out = static_cast<size_t>(value);
  return true;
}

bool ParseDouble(const char* text, double& out) {
  if (!text || !*text) {
    return false;
  }

  char* end = nullptr;
  errno = 0;
  out = std::strtod(text, &end);
  return errno == 0 && end && *end == '\0';
}

void Usage(const char* argv0) {
  std::fprintf(
      stderr,
      "usage: %s [--stack arq|kcp|both] [--mode bulk|ping] [--bytes N] "
      "[--chunk N] [--pings N] [--drop N] [--timeout S]\n",
      argv0);
}

}  // namespace

int main(int argc, char** argv) {
  Logger::SetThreshold(mgkl::kError);
  Options opts;

  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    auto next = [&]() { return i + 1 < argc ? argv[++i] : nullptr; };

    if (arg == "--stack") {
      const char* value = next();

      if (!value) {
        Usage(argv[0]);
        return 2;
      }

      opts.stack = value;
    } else if (arg == "--mode") {
      const char* value = next();

      if (!value) {
        Usage(argv[0]);
        return 2;
      }

      if (std::string(value) == "bulk") {
        opts.mode = Mode::kBulk;
      } else if (std::string(value) == "ping") {
        opts.mode = Mode::kPing;
      } else {
        Usage(argv[0]);
        return 2;
      }
    } else if (arg == "--bytes") {
      if (!ParseSize(next(), opts.bytes)) {
        Usage(argv[0]);
        return 2;
      }
    } else if (arg == "--chunk") {
      if (!ParseSize(next(), opts.chunk)) {
        Usage(argv[0]);
        return 2;
      }
    } else if (arg == "--pings") {
      size_t value = 0;

      if (!ParseSize(next(), value) || value == 0 || value > 1000000) {
        Usage(argv[0]);
        return 2;
      }

      opts.pings = static_cast<int>(value);
    } else if (arg == "--drop") {
      size_t value = 0;

      if (!ParseSize(next(), value) || value > 1000000) {
        Usage(argv[0]);
        return 2;
      }

      opts.drop = static_cast<int>(value);
    } else if (arg == "--timeout") {
      if (!ParseDouble(next(), opts.timeout_sec) || opts.timeout_sec <= 0.0) {
        Usage(argv[0]);
        return 2;
      }
    } else {
      Usage(argv[0]);
      return 2;
    }
  }

  if (opts.stack != "arq" && opts.stack != "kcp" && opts.stack != "both") {
    Usage(argv[0]);
    return 2;
  }

  if (opts.mode == Mode::kBulk && opts.bytes == 0) {
    Usage(argv[0]);
    return 2;
  }

  if (opts.chunk == 0 || opts.chunk > 65536) {
    Usage(argv[0]);
    return 2;
  }

  if (opts.drop == 1) {
    std::fprintf(stderr, "--drop 1 would drop every datagram\n");
    return 2;
  }

  const bool run_arq_bench = opts.stack == "arq" || opts.stack == "both";
  const bool run_kcp_bench = opts.stack == "kcp" || opts.stack == "both";

  bool ok = true;

  if (run_arq_bench) {
    ok = PrintResult("arq", opts, RunArq(opts)) && ok;
  }

  if (run_kcp_bench) {
    ok = PrintResult("kcp", opts, RunKcp(opts)) && ok;
  }

  return ok ? 0 : 1;
}
