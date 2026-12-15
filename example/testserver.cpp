// M4 game-side demo: length-prefixed frames on top of the reactor.
//
//   ./testserver server [--port 8080] [--threads 2]
//                     [--heartbeat-timeout 15] [--broadcast-interval 5]
//   ./testserver client [--host 127.0.0.1] [--port 8080] [--duration 10]
//                     [--heartbeat-interval 2] [--idle]
//
// Tiers:
//   1. echo        - ECHO_REQ is answered with ECHO_RESP
//   2. heartbeat   - clients send HEARTBEAT; idle peers get KICK + shutdown
//   3. broadcast   - runEvery fans a BROADCAST frame out to all peers

#include "Buffer.hpp"
#include "LengthPrefixedCodec.hpp"
#include "Logger.hpp"
#include "SignalSource.hpp"
#include "TcpClient.hpp"
#include "TcpConnection.hpp"
#include "TcpServer.hpp"
#include "Timestamp.hpp"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

using namespace mgkl;

namespace {

enum MessageId : uint32_t {
    kEchoReq = 1,
    kEchoResp = 2,
    kHeartbeat = 3,
    kHeartbeatAck = 4,
    kBroadcast = 5,
    kKick = 6,
};

struct ServerOptions {
    uint16_t port = 8080;
    int threads = 2;
    double heartbeatTimeoutSec = 15.0;
    double broadcastIntervalSec = 5.0;
};

struct ClientOptions {
    std::string host = "127.0.0.1";
    uint16_t port = 8080;
    double durationSec = 10.0;
    double heartbeatIntervalSec = 2.0;
    bool idle = false;
};

void printServerUsage(const char * argv0) {
    std::fprintf(stderr,
                 "usage: %s server [--port N] [--threads N] "
                 "[--heartbeat-timeout S] [--broadcast-interval S]\n", argv0);
}

void printClientUsage(const char * argv0) {
    std::fprintf(stderr,
                 "usage: %s client [--host H] [--port N] [--duration S] "
                 "[--heartbeat-interval S] [--idle]\n", argv0);
}

struct PeerState {
    std::weak_ptr<TcpConnection> conn;
    std::chrono::steady_clock::time_point lastSeen;
};

int runServer(int argc, char ** argv) {
    ServerOptions opts;

    for (int i = 2; i < argc; ++i) {
        std::string arg = argv[i];
        auto next = [&]() { return i + 1 < argc ? argv[++i] : ""; };

        if (arg == "--port")
            opts.port = static_cast<uint16_t>(std::atoi(next()));
        else if (arg == "--threads")
            opts.threads = std::atoi(next());
        else if (arg == "--heartbeat-timeout")
            opts.heartbeatTimeoutSec = std::atof(next());
        else if (arg == "--broadcast-interval")
            opts.broadcastIntervalSec = std::atof(next());
        else {
            printServerUsage(argv[0]);
            return 2;
        }
    }

    EventLoop loop;

    SignalSource shutdown(&loop, { SIGINT, SIGTERM }, [&loop](int sig) {
        LOG_INFO("received signal %d, shutting down", sig);
        loop.quit();
    });

    LengthPrefixedCodec codec;
    std::mutex peersMutex;
    std::unordered_map<const TcpConnection *, PeerState> peers;

    TcpServer server(&loop, AnyAddress(opts.port, "0.0.0.0"), "game-demo");
    server.setThreadNum(opts.threads);

    server.setConnectionCallback([&peersMutex, &peers](const TcpConnectionPtr & conn) {
        {
            std::lock_guard<std::mutex> lock(peersMutex);

            if (conn->connected()) {
                peers[conn.get()] = PeerState { conn, std::chrono::steady_clock::now() };
            } else {
                peers.erase(conn.get());
            }
        }

        LOG_INFO("peer %s %s (%s)", conn->name().c_str(),
                 conn->connected() ? "up" : "down",
                 conn->peerAddress().toIpPort().c_str());
    });

    server.setMessageCallback([&codec, &peersMutex, &peers](const TcpConnectionPtr & conn,
                                                            Buffer * buf, Timestamp receiveTime) {
        const bool ok = codec.decode(*buf, receiveTime, [&](const CodecMessage & msg, Timestamp) {
            {
                std::lock_guard<std::mutex> lock(peersMutex);
                auto it = peers.find(conn.get());

                if (it != peers.end()) {
                    it->second.lastSeen = std::chrono::steady_clock::now();
                }
            }

            switch (msg.msgId) {
            case kEchoReq:
                conn->send(codec.encode(CodecMessage { kEchoResp, msg.payload }));
                break;

            case kHeartbeat:
                conn->send(codec.encode(CodecMessage { kHeartbeatAck, "pong" }));
                break;

            default:
                LOG_INFO("peer %s: ignoring msgId=%u", conn->name().c_str(), msg.msgId);
                break;
            }
        });

        if (!ok) {
            LOG_ERROR("peer %s: protocol error, closing", conn->name().c_str());
            conn->forceClose();
        }
    });

    if (opts.heartbeatTimeoutSec > 0.0) {
        const auto timeout = std::chrono::duration_cast<std::chrono::steady_clock::duration>(
            std::chrono::duration<double>(opts.heartbeatTimeoutSec));

        loop.runEvery(1.0, [&peersMutex, &peers, &codec, timeout]() {
            const auto now = std::chrono::steady_clock::now();
            std::vector<TcpConnectionPtr> idle;

            {
                std::lock_guard<std::mutex> lock(peersMutex);

                for (auto it = peers.begin(); it != peers.end();) {
                    TcpConnectionPtr conn = it->second.conn.lock();

                    if (!conn) {
                        it = peers.erase(it);
                    } else if (now - it->second.lastSeen > timeout) {
                        // 保留条目：由关闭回调统一 erase，避免擦除与并发
                        // 心跳更新之间的边界误杀
                        idle.push_back(conn);
                        ++it;
                    } else {
                        ++it;
                    }
                }
            }

            for (const TcpConnectionPtr & conn : idle) {
                LOG_INFO("peer %s: heartbeat timeout, kicking", conn->name().c_str());
                conn->send(codec.encode(CodecMessage { kKick, "heartbeat timeout" }));
                conn->forceClose();
            }
        });
    }

    if (opts.broadcastIntervalSec > 0.0) {
        loop.runEvery(opts.broadcastIntervalSec, [&peersMutex, &peers, &codec]() {
            std::vector<TcpConnectionPtr> targets;

            {
                std::lock_guard<std::mutex> lock(peersMutex);

                for (auto & item : peers) {
                    if (TcpConnectionPtr conn = item.second.conn.lock()) {
                        targets.push_back(conn);
                    }
                }
            }

            const std::string frame = codec.encode(CodecMessage { kBroadcast, "server tick" });

            for (const TcpConnectionPtr & conn : targets) {
                conn->send(frame);
            }
        });
    }

    server.start();
    LOG_INFO("game demo listening on %s (heartbeat %.1fs, broadcast %.1fs)",
             server.listenAddress().toIpPort().c_str(),
             opts.heartbeatTimeoutSec, opts.broadcastIntervalSec);

    loop.loop();

    // 清空弱引用表，避免示例状态残留到 TcpServer 析构之后
    {
        std::lock_guard<std::mutex> lock(peersMutex);
        peers.clear();
    }

    return 0;
}

int runClient(int argc, char ** argv) {
    ClientOptions opts;

    for (int i = 2; i < argc; ++i) {
        std::string arg = argv[i];
        auto next = [&]() { return i + 1 < argc ? argv[++i] : ""; };

        if (arg == "--host")
            opts.host = next();
        else if (arg == "--port")
            opts.port = static_cast<uint16_t>(std::atoi(next()));
        else if (arg == "--duration")
            opts.durationSec = std::atof(next());
        else if (arg == "--heartbeat-interval")
            opts.heartbeatIntervalSec = std::atof(next());
        else if (arg == "--idle")
            opts.idle = true;
        else {
            printClientUsage(argv[0]);
            return 2;
        }
    }

    EventLoop loop;

    SignalSource shutdown(&loop, { SIGINT, SIGTERM }, [&loop](int sig) {
        LOG_INFO("received signal %d, shutting down", sig);
        loop.quit();
    });

    const std::string endpoint = (opts.host.find(':') != std::string::npos)
                                     ? "[" + opts.host + "]:" + std::to_string(opts.port)
                                     : opts.host + ":" + std::to_string(opts.port);

    LengthPrefixedCodec codec;
    TcpClient client(&loop, endpoint, "game-client");

    client.setConnectionCallback([&loop, &codec](const TcpConnectionPtr & conn) {
        if (conn->connected()) {
            LOG_INFO("connected to %s", conn->peerAddress().toIpPort().c_str());
            conn->send(codec.encode(CodecMessage { kEchoReq, "hello from client" }));
        } else {
            LOG_INFO("disconnected");
            loop.quit();
        }
    });

    client.setMessageCallback([&loop, &codec](const TcpConnectionPtr & conn,
                                              Buffer * buf, Timestamp receiveTime) {
        const bool ok = codec.decode(*buf, receiveTime, [&](const CodecMessage & msg, Timestamp) {
            switch (msg.msgId) {
            case kEchoResp:
                LOG_INFO("echo: %s", msg.payload.c_str());
                break;

            case kHeartbeatAck:
                LOG_INFO("heartbeat ack: %s", msg.payload.c_str());
                break;

            case kBroadcast:
                LOG_INFO("broadcast: %s", msg.payload.c_str());
                break;

            case kKick:
                LOG_INFO("kicked: %s", msg.payload.c_str());
                conn->shutdown();
                break;

            default:
                LOG_INFO("unknown msgId=%u", msg.msgId);
                break;
            }
        });

        if (!ok) {
            LOG_ERROR("protocol error from server, closing");
            loop.quit();
        }
    });

    if (!opts.idle && opts.heartbeatIntervalSec > 0.0) {
        loop.runEvery(opts.heartbeatIntervalSec, [&client, &codec]() {
            if (client.connected()) {
                client.connection()->send(codec.encode(CodecMessage { kHeartbeat, "ping" }));
            }
        });
    }

    loop.runAfter(opts.durationSec, [&loop]() { loop.quit(); });
    client.connect();
    loop.loop();
    return 0;
}

}  // namespace

int main(int argc, char ** argv) {
    const std::string mode = argc > 1 ? argv[1] : "server";

    if (mode == "server")
        return runServer(argc, argv);

    if (mode == "client")
        return runClient(argc, argv);

    std::fprintf(stderr, "unknown mode '%s'\n", mode.c_str());
    printServerUsage(argv[0]);
    printClientUsage(argv[0]);
    return 2;
}
