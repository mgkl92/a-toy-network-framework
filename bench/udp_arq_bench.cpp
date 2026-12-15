// M5 baseline: the in-house ARQ vs official KCP, same EventLoop + UDP path.
//
//   ./mgkl_udp_bench --stack arq|kcp|both --mode bulk|ping
//                    [--bytes N] [--chunk N] [--pings N] [--drop N]
//
// --drop N drops every Nth datagram in each direction (N=0 disables).
// bulk reports transfer time and throughput; ping reports min/avg RTT.

#include "AnyAddress.hpp"
#include "ArqSession.hpp"
#include "Channel.hpp"
#include "DgramEndpoint.hpp"
#include "DgramServer.hpp"
#include "EventLoop.hpp"
#include "Logger.hpp"
#include "Timestamp.hpp"

#include "ikcp.h"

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

using namespace mgkl;

namespace {

using Clock = std::chrono::steady_clock;

constexpr size_t kPingSize = 64;
constexpr uint32_t kKcpConv = 0x4D4B4350;  // "MKCP"

enum class Mode {
    Bulk,
    Ping,
};

struct Options {
    std::string stack = "both";
    Mode mode = Mode::Bulk;
    size_t bytes = 4 * 1024 * 1024;
    size_t chunk = 4096;
    int pings = 20;
    int drop = 0;
    double timeoutSec = 60.0;
};

struct Result {
    bool ok = false;
    double elapsedMs = 0.0;
    double mibPerSec = 0.0;
    double minRttMs = 0.0;
    double avgRttMs = 0.0;
    uint64_t retransmits = 0;
    uint64_t packetsSent = 0;
    uint64_t fastRetransmits = 0;
    uint64_t rtoFires = 0;
    size_t delivered = 0;
};

double msSince(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

uint32_t iclockMs() {
    return static_cast<uint32_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch())
            .count());
}

std::string makeChunk(size_t size) {
    std::string chunk(size, '\0');

    for (size_t i = 0; i < size; ++i) {
        chunk[i] = static_cast<char>('a' + (i % 26));
    }

    return chunk;
}

// 单向/双向丢包 relay：首个来源视为 client，另一个来源视为 server
class Relay {
public:
    Relay(EventLoop * loop, const AnyAddress & serverAddr, int dropEvery):
        serverAddr_(serverAddr),
        dropEvery_(dropEvery),
        endpoint_(loop, AnyAddress(0, "127.0.0.1"), "bench-relay") {
        endpoint_.setMessageCallback([this](const AnyAddress & from, const char * data, size_t len,
                                            Timestamp) {
            if (!haveClient_ || from.toIpPort() == clientAddr_.toIpPort()) {
                clientAddr_ = from;
                haveClient_ = true;

                if (dropEvery_ > 0 && ++clientDatagrams_ % dropEvery_ == 0) {
                    return;
                }

                endpoint_.sendTo(serverAddr_, data, len);
            } else {
                if (dropEvery_ > 0 && ++serverDatagrams_ % dropEvery_ == 0) {
                    return;
                }

                endpoint_.sendTo(clientAddr_, data, len);
            }
        });
        endpoint_.start();
    }

    const AnyAddress & address() const {
        return endpoint_.localAddress();
    }

private:
    AnyAddress serverAddr_;
    int dropEvery_;
    AnyAddress clientAddr_;
    bool haveClient_ = false;
    int clientDatagrams_ = 0;
    int serverDatagrams_ = 0;
    DgramServer endpoint_;
};

int kcpOutput(const char * data, int len, ikcpcb *, void * user);

struct KcpSide {
    DgramEndpoint * endpoint = nullptr;
    ikcpcb * kcp = nullptr;
    AnyAddress peer;
    bool peerSet = false;
    std::function<void(const char *, size_t)> onData;

    ~KcpSide() {
        if (kcp) {
            ikcp_release(kcp);
        }
    }
};

int kcpOutput(const char * data, int len, ikcpcb *, void * user) {
    auto * side = static_cast<KcpSide *>(user);

    if (!side->peerSet) {
        return 0;
    }

    side->endpoint->sendTo(side->peer, data, static_cast<size_t>(len));
    return 0;
}

ikcpcb * makeKcp(KcpSide & side) {
    ikcpcb * kcp = ikcp_create(kKcpConv, &side);

    if (!kcp) {
        std::fprintf(stderr, "ikcp_create failed\n");
        std::exit(1);
    }

    ikcp_setoutput(kcp, kcpOutput);
    ikcp_nodelay(kcp, 1, 10, 2, 1);  // no congestion control, fast resend
    ikcp_wndsize(kcp, 32, 32);
    ikcp_setmtu(kcp, 1200);
    return kcp;
}

void kcpSend(KcpSide & side, const char * data, size_t len) {
    if (ikcp_send(side.kcp, data, static_cast<int>(len)) < 0) {
        std::fprintf(stderr, "ikcp_send failed (%zu bytes)\n", len);
        std::exit(1);
    }

    ikcp_flush(side.kcp);
}

void kcpInput(KcpSide & side, const AnyAddress & from, const char * data, size_t len) {
    if (!side.peerSet) {
        side.peer = from;
        side.peerSet = true;
    } else if (from.toIpPort() != side.peer.toIpPort()) {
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

        side.onData(buf, static_cast<size_t>(n));
    }
}

class KcpTicker {
public:
    KcpTicker(EventLoop * loop, std::function<void()> cb, int intervalMs):
        cb_(std::move(cb)), fd_(::timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC)) {
        if (fd_ < 0) {
            std::perror("timerfd_create");
            std::exit(1);
        }

        channel_.reset(new Channel(loop, fd_));
        channel_->setReadCallback([this](Timestamp) {
            uint64_t expirations = 0;

            while (::read(fd_, &expirations, sizeof(expirations)) > 0) {
            }

            cb_();
        });

        itimerspec its;
        its.it_interval.tv_sec = 0;
        its.it_interval.tv_nsec = static_cast<long>(intervalMs) * 1000000L;
        its.it_value = its.it_interval;

        if (::timerfd_settime(fd_, 0, &its, nullptr) < 0) {
            std::perror("timerfd_settime");
            std::exit(1);
        }

        channel_->enableReading();
    }

    ~KcpTicker() {
        channel_->disableAll();
        channel_->remove();
        ::close(fd_);
    }

private:
    std::function<void()> cb_;
    int fd_;
    std::unique_ptr<Channel> channel_;
};

Result runArq(const Options & opts) {
    Result result;
    EventLoop loop;

    ArqSession server(&loop, AnyAddress(0, "127.0.0.1"), "bench-arq-srv");
    ArqSession client(&loop, AnyAddress(0, "127.0.0.1"), "bench-arq-cli");
    std::unique_ptr<Relay> relay;
    AnyAddress target;

    size_t received = 0;
    int pingsDone = 0;
    double rttSum = 0.0;
    double rttMin = 1e9;
    bool finished = false;
    Clock::time_point start = Clock::now();
    Clock::time_point pingSent = start;

    auto finish = [&](bool ok) {
        if (finished) {
            return;
        }

        finished = true;
        result.ok = ok;
        result.elapsedMs = msSince(start);
        const ArqSession::Stats stats = client.stats();
        result.retransmits = stats.packetsRetransmitted;
        result.packetsSent = stats.packetsSent;
        result.fastRetransmits = stats.fastRetransmits;
        result.rtoFires = stats.rtoFires;

        if (opts.mode == Mode::Bulk) {
            result.delivered = received;
            result.mibPerSec =
                (static_cast<double>(received) / (1024.0 * 1024.0)) / (result.elapsedMs / 1000.0);
        } else {
            result.delivered = static_cast<size_t>(pingsDone) * kPingSize;
            result.minRttMs = pingsDone > 0 ? rttMin : 0.0;
            result.avgRttMs = pingsDone > 0 ? rttSum / pingsDone : 0.0;
        }

        loop.quit();
    };

    if (opts.drop > 0) {
        relay.reset(new Relay(&loop, server.localAddress(), opts.drop));
        target = relay->address();
    } else {
        target = server.localAddress();
    }

    if (opts.mode == Mode::Bulk) {
        server.setMessageCallback([&](const std::string & message) {
            received += message.size();

            if (received >= opts.bytes) {
                finish(true);
            }
        });
    } else {
        server.setMessageCallback([&](const std::string & message) {
            server.send(message);
        });

        client.setMessageCallback([&](const std::string &) {
            const double rtt = msSince(pingSent);
            rttSum += rtt;
            rttMin = std::min(rttMin, rtt);
            ++pingsDone;

            if (pingsDone >= opts.pings) {
                finish(true);
            } else {
                pingSent = Clock::now();
                client.send(std::string(kPingSize, 'p'));
            }
        });
    }

    client.connect(target);
    start = Clock::now();

    if (opts.mode == Mode::Bulk) {
        for (size_t offset = 0; offset < opts.bytes; offset += opts.chunk) {
            const size_t size = std::min(opts.chunk, opts.bytes - offset);
            client.send(makeChunk(size));
        }
    } else {
        pingSent = Clock::now();
        client.send(std::string(kPingSize, 'p'));
    }

    loop.runAfter(opts.timeoutSec, [&loop]() { loop.quit(); });
    loop.loop();

    if (!finished) {
        result.elapsedMs = msSince(start);
        const ArqSession::Stats stats = client.stats();
        result.retransmits = stats.packetsRetransmitted;
        result.packetsSent = stats.packetsSent;
        result.fastRetransmits = stats.fastRetransmits;
        result.rtoFires = stats.rtoFires;
        result.delivered = received;
    }

    return result;
}

Result runKcp(const Options & opts) {
    Result result;
    EventLoop loop;

    DgramEndpoint serverEndpoint(&loop, AnyAddress(0, "127.0.0.1"), "bench-kcp-srv");
    DgramEndpoint clientEndpoint(&loop, AnyAddress(0, "127.0.0.1"), "bench-kcp-cli");
    std::unique_ptr<Relay> relay;
    AnyAddress target;

    KcpSide serverSide;
    KcpSide clientSide;
    serverSide.endpoint = &serverEndpoint;
    clientSide.endpoint = &clientEndpoint;
    serverSide.kcp = makeKcp(serverSide);
    clientSide.kcp = makeKcp(clientSide);

    size_t received = 0;
    int pingsDone = 0;
    double rttSum = 0.0;
    double rttMin = 1e9;
    std::string pingBuffer;
    bool finished = false;
    Clock::time_point start = Clock::now();
    Clock::time_point pingSent = start;

    auto finish = [&](bool ok) {
        if (finished) {
            return;
        }

        finished = true;
        result.ok = ok;
        result.elapsedMs = msSince(start);
        result.retransmits = clientSide.kcp->xmit;

        if (opts.mode == Mode::Bulk) {
            result.delivered = received;
            result.mibPerSec =
                (static_cast<double>(received) / (1024.0 * 1024.0)) / (result.elapsedMs / 1000.0);
        } else {
            result.delivered = static_cast<size_t>(pingsDone) * kPingSize;
            result.minRttMs = pingsDone > 0 ? rttMin : 0.0;
            result.avgRttMs = pingsDone > 0 ? rttSum / pingsDone : 0.0;
        }

        loop.quit();
    };

    if (opts.drop > 0) {
        relay.reset(new Relay(&loop, serverEndpoint.localAddress(), opts.drop));
        target = relay->address();
    } else {
        target = serverEndpoint.localAddress();
    }

    serverSide.onData = [&](const char * data, size_t len) {
        if (opts.mode == Mode::Bulk) {
            received += len;

            if (received >= opts.bytes) {
                finish(true);
            }
        } else {
            kcpSend(serverSide, data, len);
        }
    };

    clientSide.onData = [&](const char * data, size_t len) {
        if (opts.mode != Mode::Ping) {
            return;
        }

        pingBuffer.append(data, len);

        while (pingBuffer.size() >= kPingSize) {
            const double rtt = msSince(pingSent);
            rttSum += rtt;
            rttMin = std::min(rttMin, rtt);
            ++pingsDone;
            pingBuffer.erase(0, kPingSize);

            if (pingsDone >= opts.pings) {
                finish(true);
                return;
            }

            pingSent = Clock::now();
            const std::string ping(kPingSize, 'p');
            kcpSend(clientSide, ping.data(), ping.size());
        }
    };

    serverEndpoint.setMessageCallback([&](const AnyAddress & from, const char * data, size_t len,
                                          Timestamp) {
        kcpInput(serverSide, from, data, len);
    });
    clientEndpoint.setMessageCallback([&](const AnyAddress & from, const char * data, size_t len,
                                          Timestamp) {
        kcpInput(clientSide, from, data, len);
    });

    serverEndpoint.start();
    clientEndpoint.start();

    clientSide.peer = target;
    clientSide.peerSet = true;

    KcpTicker ticker(&loop, [&]() {
        const uint32_t now = iclockMs();
        ikcp_update(serverSide.kcp, now);
        ikcp_update(clientSide.kcp, now);
    }, 5);

    start = Clock::now();

    if (opts.mode == Mode::Bulk) {
        for (size_t offset = 0; offset < opts.bytes; offset += opts.chunk) {
            const size_t size = std::min(opts.chunk, opts.bytes - offset);
            const std::string chunk = makeChunk(size);
            kcpSend(clientSide, chunk.data(), chunk.size());
        }
    } else {
        pingSent = Clock::now();
        const std::string ping(kPingSize, 'p');
        kcpSend(clientSide, ping.data(), ping.size());
    }

    loop.runAfter(opts.timeoutSec, [&loop]() { loop.quit(); });
    loop.loop();

    if (!finished) {
        result.elapsedMs = msSince(start);
        result.retransmits = clientSide.kcp->xmit;
        result.delivered = received;
    }

    return result;
}

bool printResult(const char * stack, const Options & opts, const Result & result) {
    if (opts.mode == Mode::Bulk) {
        std::printf("%-3s bulk bytes=%zu chunk=%zu drop=%d elapsed=%.2fms "
                    "throughput=%.2fMiB/s delivered=%zu retrans=%llu",
                    stack, opts.bytes, opts.chunk, opts.drop, result.elapsedMs,
                    result.mibPerSec, result.delivered,
                    static_cast<unsigned long long>(result.retransmits));

        if (std::string(stack) == "arq") {
            std::printf(" sends=%llu fast=%llu rto=%llu",
                        static_cast<unsigned long long>(result.packetsSent),
                        static_cast<unsigned long long>(result.fastRetransmits),
                        static_cast<unsigned long long>(result.rtoFires));
        }

        std::printf("\n");
    } else {
        std::printf("%-3s ping pings=%d drop=%d elapsed=%.2fms min_rtt=%.2fms "
                    "avg_rtt=%.2fms delivered=%zu retrans=%llu",
                    stack, opts.pings, opts.drop, result.elapsedMs, result.minRttMs,
                    result.avgRttMs, result.delivered,
                    static_cast<unsigned long long>(result.retransmits));

        if (std::string(stack) == "arq") {
            std::printf(" fast=%llu rto=%llu",
                        static_cast<unsigned long long>(result.fastRetransmits),
                        static_cast<unsigned long long>(result.rtoFires));
        }

        std::printf("\n");
    }

    if (!result.ok) {
        std::printf("%-3s FAILED (timeout)\n", stack);
    }

    return result.ok;
}

bool parseSize(const char * text, size_t & out) {
    if (!text || !*text) {
        return false;
    }

    char * end = nullptr;
    errno = 0;
    unsigned long long value = std::strtoull(text, &end, 10);

    if (errno != 0 || !end || *end != '\0') {
        return false;
    }

    out = static_cast<size_t>(value);
    return true;
}

bool parseDouble(const char * text, double & out) {
    if (!text || !*text) {
        return false;
    }

    char * end = nullptr;
    errno = 0;
    out = std::strtod(text, &end);
    return errno == 0 && end && *end == '\0';
}

void usage(const char * argv0) {
    std::fprintf(stderr,
                 "usage: %s [--stack arq|kcp|both] [--mode bulk|ping] [--bytes N] "
                 "[--chunk N] [--pings N] [--drop N] [--timeout S]\n", argv0);
}

}  // namespace

int main(int argc, char ** argv) {
    Logger::setThreshold(ERROR);
    Options opts;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        auto next = [&]() { return i + 1 < argc ? argv[++i] : nullptr; };

        if (arg == "--stack") {
            const char * value = next();

            if (!value) {
                usage(argv[0]);
                return 2;
            }

            opts.stack = value;
        } else if (arg == "--mode") {
            const char * value = next();

            if (!value) {
                usage(argv[0]);
                return 2;
            }

            if (std::string(value) == "bulk") {
                opts.mode = Mode::Bulk;
            } else if (std::string(value) == "ping") {
                opts.mode = Mode::Ping;
            } else {
                usage(argv[0]);
                return 2;
            }
        } else if (arg == "--bytes") {
            if (!parseSize(next(), opts.bytes)) {
                usage(argv[0]);
                return 2;
            }
        } else if (arg == "--chunk") {
            if (!parseSize(next(), opts.chunk)) {
                usage(argv[0]);
                return 2;
            }
        } else if (arg == "--pings") {
            size_t value = 0;

            if (!parseSize(next(), value) || value == 0 || value > 1000000) {
                usage(argv[0]);
                return 2;
            }

            opts.pings = static_cast<int>(value);
        } else if (arg == "--drop") {
            size_t value = 0;

            if (!parseSize(next(), value) || value > 1000000) {
                usage(argv[0]);
                return 2;
            }

            opts.drop = static_cast<int>(value);
        } else if (arg == "--timeout") {
            if (!parseDouble(next(), opts.timeoutSec) || opts.timeoutSec <= 0.0) {
                usage(argv[0]);
                return 2;
            }
        } else {
            usage(argv[0]);
            return 2;
        }
    }

    if (opts.stack != "arq" && opts.stack != "kcp" && opts.stack != "both") {
        usage(argv[0]);
        return 2;
    }

    if (opts.mode == Mode::Bulk && opts.bytes == 0) {
        usage(argv[0]);
        return 2;
    }

    if (opts.chunk == 0 || opts.chunk > 65536) {
        usage(argv[0]);
        return 2;
    }

    if (opts.drop == 1) {
        std::fprintf(stderr, "--drop 1 would drop every datagram\n");
        return 2;
    }

    const bool runArqBench = opts.stack == "arq" || opts.stack == "both";
    const bool runKcpBench = opts.stack == "kcp" || opts.stack == "both";

    bool ok = true;

    if (runArqBench) {
        ok = printResult("arq", opts, runArq(opts)) && ok;
    }

    if (runKcpBench) {
        ok = printResult("kcp", opts, runKcp(opts)) && ok;
    }

    return ok ? 0 : 1;
}
