#include "mgkl/tls/https_server.h"

#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>

#include "mgkl/http/http_transport.h"
#include "mgkl/log/logger.h"
#include "mgkl/net/callbacks.h"
#include "mgkl/net/tcp_connection.h"
#include "mgkl/net/tcp_server.h"
#include "tls_session.h"

namespace mgkl {

namespace {

class TlsServerTransport : public HttpTransport {
 public:
  TlsServerTransport(EventLoop* loop, const AnyAddress& listen_addr,
                     std::string name, std::shared_ptr<TlsContext> ctx)
      : ctx_(std::move(ctx)), server_(loop, listen_addr, std::move(name)) {
    if (!ctx_) {
      error_ = Status::Failure(ErrorCode::kTlsInit, 0);
    }

    server_.SetConnectionCallback(
        [this](const TcpConnectionPtr& conn) { OnConnection(conn); });
    server_.SetMessageCallback(mgkl::MessageCallback());
  }

  ~TlsServerTransport() override {
    server_.SetConnectionCallback(ConnectionCallback());
    server_.SetMessageCallback(mgkl::MessageCallback());
  }

  void SetSessionCallback(const SessionCallback& cb) override {
    session_callback_ = cb;
  }

  void SetThreadNum(int num_threads) override {
    server_.SetThreadNum(num_threads);
  }

  Status Start() override {
    if (!error_.Ok()) {
      return error_;
    }

    if (!ctx_->Ok()) {
      return ctx_->Error();
    }

    return server_.Start();
  }

  AnyAddress ListenAddress() const override { return server_.ListenAddress(); }

 private:
  void OnConnection(const TcpConnectionPtr& conn) {
    if (conn->Connected()) {
      auto session = std::make_shared<TlsSession>(conn, ctx_->NativeHandle());

      {
        std::lock_guard<std::mutex> lock(mutex_);
        sessions_[conn.get()] = session;
      }

      session->Start();

      if (session_callback_) {
        session_callback_(session);
      }
    } else {
      std::shared_ptr<TlsSession> session;

      {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it = sessions_.find(conn.get());

        if (it != sessions_.end()) {
          session = it->second;
          sessions_.erase(it);
        }
      }

      if (session) {
        session->NotifyClosed();
      }
    }
  }

  std::shared_ptr<TlsContext> ctx_;
  Status error_;
  SessionCallback session_callback_;
  std::mutex mutex_;
  std::unordered_map<const TcpConnection*, std::shared_ptr<TlsSession>>
      sessions_;
  TcpServer server_;
};

std::unique_ptr<HttpTransport> MakeTlsTransport(
    EventLoop* loop, const AnyAddress& listen_addr, std::string name,
    std::shared_ptr<TlsContext> context) {
  return std::unique_ptr<HttpTransport>(new TlsServerTransport(
      loop, listen_addr, std::move(name), std::move(context)));
}

}  // namespace

HttpsServer::HttpsServer(EventLoop* loop, const AnyAddress& listen_addr,
                         std::string name, std::shared_ptr<TlsContext> context)
    : HttpServer(loop, MakeTlsTransport(loop, listen_addr, std::move(name),
                                        std::move(context))) {}

}  // namespace mgkl
