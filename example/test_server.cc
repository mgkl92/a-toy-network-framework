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

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "mgkl/base/buffer.h"
#include "mgkl/base/timestamp.h"
#include "mgkl/codec/length_prefixed_codec.h"
#include "mgkl/log/logger.h"
#include "mgkl/net/tcp_client.h"
#include "mgkl/net/tcp_connection.h"
#include "mgkl/net/tcp_server.h"
#include "mgkl/reactor/signal_source.h"

using mgkl::AnyAddress;
using mgkl::Buffer;
using mgkl::CodecMessage;
using mgkl::CodecStatus;
using mgkl::EventLoop;
using mgkl::LengthPrefixedCodec;
using mgkl::SignalSource;
using mgkl::TcpClient;
using mgkl::TcpConnection;
using mgkl::TcpConnectionPtr;
using mgkl::TcpServer;
using mgkl::Timestamp;

namespace {

std::string EncodeFrame(const LengthPrefixedCodec& codec,
                        const CodecMessage& message) {
  auto frame = codec.Encode(message);
  return frame ? std::move(*frame) : std::string();
}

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
  double heartbeat_timeout_sec = 15.0;
  double broadcast_interval_sec = 5.0;
};

struct ClientOptions {
  std::string host = "127.0.0.1";
  uint16_t port = 8080;
  double duration_sec = 10.0;
  double heartbeat_interval_sec = 2.0;
  bool idle = false;
};

void PrintServerUsage(const char* argv0) {
  std::fprintf(stderr,
               "usage: %s server [--port N] [--threads N] "
               "[--heartbeat-timeout S] [--broadcast-interval S]\n",
               argv0);
}

void PrintClientUsage(const char* argv0) {
  std::fprintf(stderr,
               "usage: %s client [--host H] [--port N] [--duration S] "
               "[--heartbeat-interval S] [--idle]\n",
               argv0);
}

struct PeerState {
  std::weak_ptr<TcpConnection> conn;
  std::chrono::steady_clock::time_point last_seen;
};

int RunServer(int argc, char** argv) {
  ServerOptions opts;

  for (int i = 2; i < argc; ++i) {
    std::string arg = argv[i];
    auto next = [&]() { return i + 1 < argc ? argv[++i] : ""; };

    if (arg == "--port")
      opts.port = static_cast<uint16_t>(std::atoi(next()));
    else if (arg == "--threads")
      opts.threads = std::atoi(next());
    else if (arg == "--heartbeat-timeout")
      opts.heartbeat_timeout_sec = std::atof(next());
    else if (arg == "--broadcast-interval")
      opts.broadcast_interval_sec = std::atof(next());
    else {
      PrintServerUsage(argv[0]);
      return 2;
    }
  }

  EventLoop loop;

  SignalSource shutdown(&loop, {SIGINT, SIGTERM}, [&loop](int sig) {
    LOG_INFO("received signal %d, shutting down", sig);
    loop.Quit();
  });

  LengthPrefixedCodec codec;
  std::mutex peers_mutex;
  std::unordered_map<const TcpConnection*, PeerState> peers;

  TcpServer server(&loop, AnyAddress(opts.port, "0.0.0.0"), "game-demo");
  server.SetThreadNum(opts.threads);

  server.SetConnectionCallback([&peers_mutex,
                                &peers](const TcpConnectionPtr& conn) {
    {
      std::lock_guard<std::mutex> lock(peers_mutex);

      if (conn->Connected()) {
        peers[conn.get()] = PeerState{conn, std::chrono::steady_clock::now()};
      } else {
        peers.erase(conn.get());
      }
    }

    LOG_INFO("peer %s %s (%s)", conn->Name().c_str(),
             conn->Connected() ? "up" : "down",
             conn->PeerAddress().ToIpPort().c_str());
  });

  server.SetMessageCallback(
      [&codec, &peers_mutex, &peers](const TcpConnectionPtr& conn, Buffer* buf,
                                     Timestamp receive_time) {
        const CodecStatus status = codec.Decode(
            *buf, receive_time, [&](const CodecMessage& msg, Timestamp) {
              {
                std::lock_guard<std::mutex> lock(peers_mutex);
                auto it = peers.find(conn.get());

                if (it != peers.end()) {
                  it->second.last_seen = std::chrono::steady_clock::now();
                }
              }

              switch (msg.msg_id) {
                case kEchoReq:
                  conn->Send(
                      EncodeFrame(codec, CodecMessage{kEchoResp, msg.payload}));
                  break;

                case kHeartbeat:
                  conn->Send(
                      EncodeFrame(codec, CodecMessage{kHeartbeatAck, "pong"}));
                  break;

                default:
                  LOG_INFO("peer %s: ignoring msgId=%u", conn->Name().c_str(),
                           msg.msg_id);
                  break;
              }
            });

        if (status != CodecStatus::kOk) {
          LOG_ERROR("peer %s: protocol error, closing", conn->Name().c_str());
          conn->ForceClose();
        }
      });

  if (opts.heartbeat_timeout_sec > 0.0) {
    const auto timeout =
        std::chrono::duration_cast<std::chrono::steady_clock::duration>(
            std::chrono::duration<double>(opts.heartbeat_timeout_sec));

    loop.RunEvery(1.0, [&peers_mutex, &peers, &codec, timeout]() {
      const auto now = std::chrono::steady_clock::now();
      std::vector<TcpConnectionPtr> idle;

      {
        std::lock_guard<std::mutex> lock(peers_mutex);

        for (auto it = peers.begin(); it != peers.end();) {
          TcpConnectionPtr conn = it->second.conn.lock();

          if (!conn) {
            it = peers.erase(it);
          } else if (now - it->second.last_seen > timeout) {
            // 保留条目：由关闭回调统一 erase，避免擦除与并发
            // 心跳更新之间的边界误杀
            idle.push_back(conn);
            ++it;
          } else {
            ++it;
          }
        }
      }

      for (const TcpConnectionPtr& conn : idle) {
        LOG_INFO("peer %s: heartbeat timeout, kicking", conn->Name().c_str());
        conn->Send(
            EncodeFrame(codec, CodecMessage{kKick, "heartbeat timeout"}));
        conn->ForceClose();
      }
    });
  }

  if (opts.broadcast_interval_sec > 0.0) {
    loop.RunEvery(
        opts.broadcast_interval_sec, [&peers_mutex, &peers, &codec]() {
          std::vector<TcpConnectionPtr> targets;

          {
            std::lock_guard<std::mutex> lock(peers_mutex);

            for (auto& item : peers) {
              if (TcpConnectionPtr conn = item.second.conn.lock()) {
                targets.push_back(conn);
              }
            }
          }

          const std::string frame =
              EncodeFrame(codec, CodecMessage{kBroadcast, "server tick"});

          for (const TcpConnectionPtr& conn : targets) {
            conn->Send(frame);
          }
        });
  }

  server.Start();
  LOG_INFO("game demo listening on %s (heartbeat %.1fs, broadcast %.1fs)",
           server.ListenAddress().ToIpPort().c_str(),
           opts.heartbeat_timeout_sec, opts.broadcast_interval_sec);

  loop.Loop();

  // 清空弱引用表，避免示例状态残留到 TcpServer 析构之后
  {
    std::lock_guard<std::mutex> lock(peers_mutex);
    peers.clear();
  }

  return 0;
}

int RunClient(int argc, char** argv) {
  ClientOptions opts;

  for (int i = 2; i < argc; ++i) {
    std::string arg = argv[i];
    auto next = [&]() { return i + 1 < argc ? argv[++i] : ""; };

    if (arg == "--host")
      opts.host = next();
    else if (arg == "--port")
      opts.port = static_cast<uint16_t>(std::atoi(next()));
    else if (arg == "--duration")
      opts.duration_sec = std::atof(next());
    else if (arg == "--heartbeat-interval")
      opts.heartbeat_interval_sec = std::atof(next());
    else if (arg == "--idle")
      opts.idle = true;
    else {
      PrintClientUsage(argv[0]);
      return 2;
    }
  }

  EventLoop loop;

  SignalSource shutdown(&loop, {SIGINT, SIGTERM}, [&loop](int sig) {
    LOG_INFO("received signal %d, shutting down", sig);
    loop.Quit();
  });

  const std::string endpoint =
      (opts.host.find(':') != std::string::npos)
          ? "[" + opts.host + "]:" + std::to_string(opts.port)
          : opts.host + ":" + std::to_string(opts.port);

  LengthPrefixedCodec codec;
  TcpClient client(&loop, endpoint, "game-client");

  client.SetConnectionCallback([&loop, &codec](const TcpConnectionPtr& conn) {
    if (conn->Connected()) {
      LOG_INFO("connected to %s", conn->PeerAddress().ToIpPort().c_str());
      conn->Send(
          EncodeFrame(codec, CodecMessage{kEchoReq, "hello from client"}));
    } else {
      LOG_INFO("disconnected");
      loop.Quit();
    }
  });

  client.SetMessageCallback([&loop, &codec](const TcpConnectionPtr& conn,
                                            Buffer* buf,
                                            Timestamp receive_time) {
    const CodecStatus status = codec.Decode(
        *buf, receive_time, [&](const CodecMessage& msg, Timestamp) {
          switch (msg.msg_id) {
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
              conn->Shutdown();
              break;

            default:
              LOG_INFO("unknown msgId=%u", msg.msg_id);
              break;
          }
        });

    if (status != CodecStatus::kOk) {
      LOG_ERROR("protocol error from server, closing");
      loop.Quit();
    }
  });

  if (!opts.idle && opts.heartbeat_interval_sec > 0.0) {
    loop.RunEvery(opts.heartbeat_interval_sec, [&client, &codec]() {
      if (client.Connected()) {
        client.Connection()->Send(
            EncodeFrame(codec, CodecMessage{kHeartbeat, "ping"}));
      }
    });
  }

  loop.RunAfter(opts.duration_sec, [&loop]() { loop.Quit(); });
  client.Connect();
  loop.Loop();
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  const std::string mode = argc > 1 ? argv[1] : "server";

  if (mode == "server") return RunServer(argc, argv);

  if (mode == "client") return RunClient(argc, argv);

  std::fprintf(stderr, "unknown mode '%s'\n", mode.c_str());
  PrintServerUsage(argv[0]);
  PrintClientUsage(argv[0]);
  return 2;
}
