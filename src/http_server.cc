#include "http_server.h"

#include <algorithm>
#include <utility>

#include "buffer.h"
#include "event_loop.h"
#include "logger.h"
#include "tcp_connection.h"
#include "tcp_server.h"

namespace mgkl {

namespace {

class TcpServerTransport : public HttpTransport {
 public:
  TcpServerTransport(EventLoop* loop, const AnyAddress& listen_addr,
                     std::string name)
      : server_(loop, listen_addr, name) {
    server_.SetConnectionCallback([this](const TcpConnectionPtr& conn) {
      if (connection_callback_) {
        connection_callback_(conn);
      }
    });
    server_.SetMessageCallback([this](const TcpConnectionPtr& conn, Buffer* buf,
                                      Timestamp receive_time) {
      if (message_callback_) {
        message_callback_(conn, buf, receive_time);
      }
    });
  }

  void SetConnectionCallback(const ConnectionCallback& cb) override {
    connection_callback_ = cb;
  }

  void SetMessageCallback(const MessageCallback& cb) override {
    message_callback_ = cb;
  }

  void SetThreadNum(int num_threads) override {
    server_.SetThreadNum(num_threads);
  }

  void Start() override { server_.Start(); }

  AnyAddress ListenAddress() const override { return server_.ListenAddress(); }

  void Send(const TcpConnectionPtr& conn, const std::string& data) override {
    conn->Send(data);
  }

  void Shutdown(const TcpConnectionPtr& conn) override { conn->Shutdown(); }

  void ForceClose(const TcpConnectionPtr& conn) override { conn->ForceClose(); }

 private:
  ConnectionCallback connection_callback_;
  MessageCallback message_callback_;
  TcpServer server_;
};

}  // namespace

HttpServer::HttpServer(EventLoop* loop, const AnyAddress& listen_addr,
                       std::string name)
    : HttpServer(loop, std::unique_ptr<HttpTransport>(new TcpServerTransport(
                           loop, listen_addr, std::move(name)))) {}

HttpServer::HttpServer(EventLoop* loop,
                       std::unique_ptr<HttpTransport> transport)
    : loop_(loop),
      keep_alive_timeout_(60.0),
      idle_timer_id_(EventLoop::kInvalidTimer),
      transport_(std::move(transport)) {
  loop_->AssertInLoopThread();

  transport_->SetConnectionCallback(
      [this](const TcpConnectionPtr& conn) { OnConnection(conn); });
  transport_->SetMessageCallback(
      [this](const TcpConnectionPtr& conn, Buffer* buf,
             Timestamp receive_time) { OnMessage(conn, buf, receive_time); });
}

HttpServer::~HttpServer() {
  loop_->AssertInLoopThread();

  if (idle_timer_id_ != EventLoop::kInvalidTimer) {
    loop_->Cancel(idle_timer_id_);
  }
}

void HttpServer::SetThreadNum(int num_threads) {
  transport_->SetThreadNum(num_threads);
}

void HttpServer::Start() {
  transport_->Start();

  if (keep_alive_timeout_ > 0.0) {
    const double interval =
        std::max(0.1, std::min(1.0, keep_alive_timeout_ / 2.0));
    idle_timer_id_ = loop_->RunEvery(interval, [this]() { CheckIdle(); });
  }
}

void HttpServer::OnConnection(const TcpConnectionPtr& conn) {
  std::lock_guard<std::mutex> lock(mutex_);

  if (conn->Connected()) {
    peers_[conn.get()] = PeerState{conn, std::chrono::steady_clock::now()};
  } else {
    peers_.erase(conn.get());
  }
}

void HttpServer::OnMessage(const TcpConnectionPtr& conn, Buffer* buf,
                           Timestamp receive_time) {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = peers_.find(conn.get());

    if (it != peers_.end()) {
      it->second.last_active = std::chrono::steady_clock::now();
    }
  }

  bool close_after_reply = false;

  const bool ok = codec_.Decode(
      *buf, receive_time, [&](const CodecMessage& message, Timestamp) {
        if (close_after_reply) {
          return;  // Connection: close 后忽略残留的 pipelined 请求
        }

        HttpRequest request;

        if (!request.Parse(message.payload)) {
          SendError(conn, 400);
          close_after_reply = true;
          return;
        }

        HttpResponse response;

        if (handler_) {
          handler_(request, &response);
        } else {
          response.SetStatus(404);
          response.SetBody("not found\n");
        }

        if (!request.KeepAlive()) {
          response.SetCloseConnection(true);
        }

        transport_->Send(conn,
                         codec_.Encode(CodecMessage{0, response.ToString()}));

        if (!request.KeepAlive() || response.CloseConnection()) {
          close_after_reply = true;
        }
      });

  if (!ok) {
    LOG_ERROR("HttpServer: protocol error from %s",
              conn->PeerAddress().ToIpPort().c_str());
    SendError(conn, 400);
    close_after_reply = true;
  }

  if (close_after_reply) {
    transport_->Shutdown(conn);
  }
}

void HttpServer::SendError(const TcpConnectionPtr& conn, int status) {
  HttpResponse response;
  response.SetStatus(status);
  response.SetCloseConnection(true);
  response.SetBody("bad request\n");
  transport_->Send(conn, codec_.Encode(CodecMessage{0, response.ToString()}));
}

void HttpServer::CheckIdle() {
  const auto now = std::chrono::steady_clock::now();
  const auto timeout =
      std::chrono::duration_cast<std::chrono::steady_clock::duration>(
          std::chrono::duration<double>(keep_alive_timeout_));
  std::vector<TcpConnectionPtr> idle;

  {
    std::lock_guard<std::mutex> lock(mutex_);

    for (auto it = peers_.begin(); it != peers_.end();) {
      TcpConnectionPtr conn = it->second.conn.lock();

      if (!conn) {
        it = peers_.erase(it);
      } else if (now - it->second.last_active >= timeout) {
        idle.push_back(conn);
        it = peers_.erase(it);
      } else {
        ++it;
      }
    }
  }

  for (const TcpConnectionPtr& conn : idle) {
    LOG_INFO("HttpServer: closing idle keep-alive connection %s",
             conn->Name().c_str());
    transport_->ForceClose(conn);
  }
}

}  // namespace mgkl
