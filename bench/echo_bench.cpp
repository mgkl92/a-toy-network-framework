// mgkl echo benchmark: server mode runs the library, client mode is an
// independent load generator so measurements don't validate the library
// against itself on the critical path.
//
//   mgkl_echo_bench server --port 18000 --threads 4
//   mgkl_echo_bench client --port 18000 --conns 100 --size 512 --duration 5 [--rst]
//   mgkl_echo_bench client ... --short        # connect/send/recv/close per request
#include "TcpServer.hpp"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <signal.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

using namespace mgkl;
using Clock = std::chrono::steady_clock;

namespace {

struct Opts {
    std::string mode;
    std::string host = "127.0.0.1";
    int port = 18000;
    int threads = 4;
    int conns = 100;
    size_t size = 512;
    int duration = 5;
    bool rst = false;
    bool shortConn = false;
};

Opts parseArgs(int argc, char ** argv) {
    Opts o;

    if (argc < 2) {
        std::fprintf(stderr, "usage: %s server|client [options]\n", argv[0]);
        std::exit(2);
    }

    o.mode = argv[1];

    for (int i = 2; i < argc; ++i) {
        std::string a = argv[i];
        auto next = [&]() { return i + 1 < argc ? argv[++i] : ""; };

        if (a == "--port")
            o.port = std::atoi(next());
        else if (a == "--host")
            o.host = next();
        else if (a == "--threads")
            o.threads = std::atoi(next());
        else if (a == "--conns")
            o.conns = std::atoi(next());
        else if (a == "--size")
            o.size = static_cast<size_t>(std::atoi(next()));
        else if (a == "--duration")
            o.duration = std::atoi(next());
        else if (a == "--rst")
            o.rst = true;
        else if (a == "--short")
            o.shortConn = true;
    }

    return o;
}

int runServer(const Opts & o) {
    EventLoop loop;
    AnyAddress addr(static_cast<uint16_t>(o.port), "0.0.0.0");
    TcpServer server(&loop, addr, "bench");
    server.setThreadNum(o.threads);

    server.setMessageCallback([](const TcpConnectionPtr & conn, Buffer * buf, Timestamp) {
        conn->send(buf->retrieveAllAsString());
    });

    // 日志静默交给外部重定向；此处仅提示就绪
    server.start();
    std::fprintf(stderr, "bench server on %s\n", addr.toIpPort().c_str());
    loop.loop();
    return 0;
}

int connectTo(const Opts & o) {
    struct addrinfo hints {};
    struct addrinfo * res = nullptr;

    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;

    std::string portStr = std::to_string(o.port);

    if (::getaddrinfo(o.host.c_str(), portStr.c_str(), &hints, &res) != 0) {
        return -1;
    }

    int fd = ::socket(res->ai_family, res->ai_socktype, res->ai_protocol);

    if (fd >= 0) {
        if (::connect(fd, res->ai_addr, res->ai_addrlen) != 0) {
            ::close(fd);
            fd = -1;
        } else if (o.rst) {
            struct linger l { 1, 0 };
            ::setsockopt(fd, SOL_SOCKET, SO_LINGER, &l, sizeof(l));
        }
    }

    ::freeaddrinfo(res);

    return fd;
}

bool setNonblock(int fd) {
    int fl = ::fcntl(fd, F_GETFL, 0);

    if (fl < 0)
        return false;

    return ::fcntl(fd, F_SETFL, fl | O_NONBLOCK) == 0;
}

double percentile(std::vector<uint64_t> & v, double p) {
    if (v.empty())
        return 0.0;

    size_t idx = static_cast<size_t>(p * (v.size() - 1));
    return v[idx] / 1000.0;  // us
}

int runClient(const Opts & o) {
    std::vector<uint64_t> samples;
    samples.reserve(1u << 16);

    uint64_t requests = 0;
    uint64_t failures = 0;

    auto payload = std::make_unique<char[]>(o.size);
    memset(payload.get(), 'm', o.size);
    const Clock::time_point started = Clock::now();

    if (o.shortConn) {
        auto deadline = Clock::now() + std::chrono::seconds(o.duration);

        while (Clock::now() < deadline) {
            auto t0 = Clock::now();
            int fd = connectTo(o);

            if (fd < 0) {
                ++failures;
                continue;
            }

            if (::send(fd, payload.get(), o.size, MSG_NOSIGNAL) == static_cast<ssize_t>(o.size)) {
                size_t got = 0;

                while (got < o.size) {
                    ssize_t n = ::recv(fd, payload.get() + got, o.size - got, 0);
                    if (n <= 0)
                        break;
                    got += static_cast<size_t>(n);
                }

                if (got == o.size) {
                    auto us = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - t0).count();
                    samples.push_back(us);
                    ++requests;
                } else {
                    ++failures;
                }
            } else {
                ++failures;
            }

            ::close(fd);
        }
    } else {
        std::vector<int> fds;
        std::vector<size_t> sent(o.conns, 0), recvPos(o.conns, 0);
        std::vector<Clock::time_point> tStart(o.conns);
        std::vector<char *> bufs(o.conns, nullptr);

        for (int i = 0; i < o.conns; ++i) {
            bufs[i] = new char[o.size];
            int fd = connectTo(o);

            if (fd < 0) {
                ++failures;
                fds.push_back(-1);
                continue;
            }

            if (!setNonblock(fd)) {
                ++failures;
                ::close(fd);
                fds.push_back(-1);
                continue;
            }

            fds.push_back(fd);
            tStart[i] = Clock::now();
            ssize_t w0 = ::send(fd, payload.get(), o.size, MSG_NOSIGNAL);
            sent[i] = w0 > 0 ? static_cast<size_t>(w0) : 0;

        }

        int epfd = ::epoll_create1(0);

        if (epfd < 0) {
            std::fprintf(stderr, "epoll_create1 failed: %s\n", std::strerror(errno));

            for (int i = 0; i < o.conns; ++i) {
                if (fds[i] >= 0)
                    ::close(fds[i]);
                delete[] bufs[i];
            }

            return 1;
        }

        epoll_event ev {};

        for (int i = 0; i < o.conns; ++i) {
            if (fds[i] >= 0) {
                ev.events = EPOLLIN | EPOLLOUT;
                ev.data.u32 = i;

                if (::epoll_ctl(epfd, EPOLL_CTL_ADD, fds[i], &ev) < 0) {
                    ++failures;
                    ::close(fds[i]);
                    fds[i] = -1;
                }
            }
        }

        auto deadline = Clock::now() + std::chrono::seconds(o.duration);
        epoll_event events[256];

        while (Clock::now() < deadline) {
            int n = ::epoll_wait(epfd, events, 256, 200);

            for (int k = 0; k < n; ++k) {
                int i = events[k].data.u32;
                int fd = fds[i];

                if (fd < 0)
                    continue;

                bool needsReset = false;

                if (events[k].events & EPOLLOUT) {
                    while (sent[i] < o.size) {
                        ssize_t w = ::send(fd, payload.get() + sent[i], o.size - sent[i], MSG_NOSIGNAL);
                        if (w > 0)
                            sent[i] += static_cast<size_t>(w);
                        else if (w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
                            break;
                        else {
                            needsReset = true;
                            break;
                        }
                    }
                }

                if (!needsReset && (events[k].events & EPOLLIN)) {
                    while (recvPos[i] < o.size) {
                        ssize_t r = ::recv(fd, bufs[i] + recvPos[i], o.size - recvPos[i], 0);
                        if (r > 0) {
                            recvPos[i] += static_cast<size_t>(r);
                        } else if (r == 0) {
                            needsReset = true;
                            break;
                        } else if (errno != EAGAIN && errno != EWOULDBLOCK) {
                            needsReset = true;
                            break;
                        }
                    }
                }

                if (!needsReset && recvPos[i] == o.size) {
                    auto us = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - tStart[i]).count();
                    samples.push_back(us);
                    ++requests;
                    // 下一次请求
                    sent[i] = 0;
                    recvPos[i] = 0;
                    tStart[i] = Clock::now();
                    ssize_t w = ::send(fd, payload.get(), o.size, MSG_NOSIGNAL);
                    sent[i] = w > 0 ? static_cast<size_t>(w) : 0;
                }

                if (needsReset) {
                    ++failures;
                    ::close(fd);
                    int nf = connectTo(o);

                    if (nf < 0) {
                        fds[i] = -1;
                        continue;
                    }

                    if (!setNonblock(nf)) {
                        ++failures;
                        ::close(nf);
                        fds[i] = -1;
                        continue;
                    }

                    fds[i] = nf;
                    ev.events = EPOLLIN | EPOLLOUT;
                    ev.data.u32 = i;

                    if (::epoll_ctl(epfd, EPOLL_CTL_ADD, nf, &ev) < 0) {
                        ++failures;
                        ::close(nf);
                        fds[i] = -1;
                        continue;
                    }

                    ssize_t w1 = ::send(nf, payload.get(), o.size, MSG_NOSIGNAL);
                    sent[i] = w1 > 0 ? static_cast<size_t>(w1) : 0;
                    recvPos[i] = 0;
                    tStart[i] = Clock::now();
                }
            }
        }

        for (int i = 0; i < o.conns; ++i) {
            if (fds[i] >= 0)
                ::close(fds[i]);
            delete[] bufs[i];
        }

        ::close(epfd);
    }

    const double secs = std::chrono::duration<double>(Clock::now() - started).count();
    std::sort(samples.begin(), samples.end());

    std::printf("requests=%llu failures=%llu throughput=%.0f req/s\n",
                (unsigned long long)requests, (unsigned long long)failures,
                requests / secs);
    std::printf("latency_us p50=%.1f p90=%.1f p99=%.1f p999=%.1f\n",
                percentile(samples, 0.50), percentile(samples, 0.90),
                percentile(samples, 0.99), percentile(samples, 0.999));

    return requests == 0 ? 1 : 0;
}

}  // namespace

int main(int argc, char ** argv) {
    ::signal(SIGPIPE, SIG_IGN);
    Opts o = parseArgs(argc, argv);

    if (o.mode == "server")
        return runServer(o);
    if (o.mode == "client")
        return runClient(o);

    std::fprintf(stderr, "unknown mode %s\n", o.mode.c_str());
    return 2;
}
