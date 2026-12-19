#include "mgkl/http/http_server.h"

#include <algorithm>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>

#include "mgkl/base/buffer.h"
#include "mgkl/http/http_request_parser.h"
#include "mgkl/log/logger.h"
#include "mgkl/net/tcp_connection.h"
#include "mgkl/net/tcp_server.h"
#include "mgkl/reactor/event_loop.h"

namespace mgkl {

namespace {

using TcpMessageCallback = mgkl::MessageCallback;

// 明文 TCP 会话：把 TcpConnection 适配成 HttpSession。
class PlainSession : public HttpSession,
                     public std::enable_shared_from_this<PlainSession> {
 public:
  explicit PlainSession(TcpConnectionPtr conn) : conn_(std::move(conn)) {}

  void Start() {
    std::weak_ptr<PlainSession> weak = shared_from_this();
    conn_->SetMessageCallback(
        [weak](const TcpConnectionPtr&, Buffer* buf, Timestamp ts) {
          if (auto self = weak.lock()) {
            if (self->message_callback_) {
              self->message_callback_(*buf, ts);
            }
          }
        });
  }

  EventLoop* GetLoop() const override { return conn_->GetLoop(); }

  const std::string& Name() const override { return conn_->Name(); }

  void SetMessageCallback(const MessageCallback& cb) override {
    message_callback_ = cb;
  }

  void SetCloseCallback(const CloseCallback& cb) override {
    close_callback_ = cb;
  }

  bool Send(const std::string& data) override { return conn_->Send(data); }

  void Shutdown() override { conn_->Shutdown(); }

  void ForceClose() override { conn_->ForceClose(); }

  void NotifyClosed() {
    conn_->SetMessageCallback(TcpMessageCallback());
    CloseCallback cb = std::move(close_callback_);
    close_callback_ = CloseCallback();

    if (cb) {
      cb();
    }
  }

 private:
  TcpConnectionPtr conn_;
  MessageCallback message_callback_;
  CloseCallback close_callback_;
};

// 明文 TCP 传输：内部维护连接与会话的映射，不向 HTTP 层泄漏 TcpConnection。
class TcpServerTransport : public HttpTransport {
 public:
  TcpServerTransport(EventLoop* loop, const AnyAddress& listen_addr,
                     std::string name)
      : server_(loop, listen_addr, std::move(name)) {
    server_.SetConnectionCallback(
        [this](const TcpConnectionPtr& conn) { OnConnection(conn); });
    server_.SetMessageCallback(TcpMessageCallback());
  }

  void SetSessionCallback(const SessionCallback& cb) override {
    session_callback_ = cb;
  }

  void SetThreadNum(int num_threads) override {
    server_.SetThreadNum(num_threads);
  }

  Status Start() override { return server_.Start(); }

  AnyAddress ListenAddress() const override { return server_.ListenAddress(); }

 private:
  void OnConnection(const TcpConnectionPtr& conn) {
    if (conn->Connected()) {
      auto session = std::make_shared<PlainSession>(conn);

      {
        std::lock_guard<std::mutex> lock(mutex_);
        sessions_[conn.get()] = session;
      }

      session->Start();

      if (session_callback_) {
        session_callback_(session);
      }
    } else {
      std::shared_ptr<PlainSession> session;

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

  SessionCallback session_callback_;
  std::mutex mutex_;
  std::unordered_map<const TcpConnection*, std::shared_ptr<PlainSession>>
      sessions_;
  TcpServer server_;
};

}  // namespace

// 每连接 HTTP 状态：只在连接所属 loop 线程访问，空闲定时器也挂在该 loop 上，
// 因此无需跨线程 peers map/mutex。
class HttpServer::SessionState {
 public:
  SessionState(HttpServer* server, const HttpSessionPtr& session)
      : server_(server),
        session_(session),
        loop_(session->GetLoop()),
        idle_timer_id_(EventLoop::kInvalidTimer),
        closed_(false),
        close_after_reply_(false) {}

  void Start(const std::shared_ptr<SessionState>& self) {
    self_ = self;
    ArmIdleTimer();
  }

  void OnMessage(Buffer& buf, Timestamp receive_time) {
    (void)receive_time;

    if (closed_ || close_after_reply_) {
      return;
    }

    ArmIdleTimer();

    for (;;) {
      HttpRequest request;
      const HttpRequestParser::Status status = parser_.Parse(buf, &request);

      if (status == HttpRequestParser::Status::kNeedMore) {
        break;
      }

      if (status != HttpRequestParser::Status::kOk) {
        server_->protocol_errors_.fetch_add(1);
        int error_status = 400;

        if (status == HttpRequestParser::Status::kHeadersTooLarge) {
          error_status = 431;
        } else if (status == HttpRequestParser::Status::kBodyTooLarge) {
          error_status = 413;
        }

        LOG_ERROR("HttpServer: protocol error status=%d",
                  static_cast<int>(status));
        SendError(error_status);
        close_after_reply_ = true;
        break;
      }

      server_->requests_.fetch_add(1);
      HttpResponse response;

      if (server_->handler_) {
        server_->handler_(request, &response);
      } else {
        response.SetStatus(404);
        response.SetBody("not found\n");
      }

      if (!request.KeepAlive()) {
        response.SetCloseConnection(true);
      }

      bool sent = false;

      if (auto session = session_.lock()) {
        sent = session->Send(response.ToString());
      }

      if (!sent) {
        server_->send_failures_.fetch_add(1);
      }

      if (!sent || !request.KeepAlive() || response.CloseConnection()) {
        close_after_reply_ = true;
        break;
      }
    }

    if (close_after_reply_) {
      ShutdownSession();
    }
  }

  void OnClose() {
    if (!closed_) {
      server_->closed_sessions_.fetch_add(1);
    }
    closed_ = true;
    CancelIdleTimer();
    session_.reset();
  }

 private:
  void ArmIdleTimer() {
    const double timeout = server_->keep_alive_timeout_;

    if (timeout <= 0.0 || closed_) {
      return;
    }

    CancelIdleTimer();
    const std::weak_ptr<SessionState> weak = self_;
    idle_timer_id_ = loop_->RunAfter(timeout, [weak]() {
      if (auto self = weak.lock()) {
        self->OnIdle();
      }
    });
  }

  void CancelIdleTimer() {
    if (idle_timer_id_ != EventLoop::kInvalidTimer) {
      loop_->Cancel(idle_timer_id_);
      idle_timer_id_ = EventLoop::kInvalidTimer;
    }
  }

  void OnIdle() {
    idle_timer_id_ = EventLoop::kInvalidTimer;

    if (closed_) {
      return;
    }

    server_->idle_closes_.fetch_add(1);

    if (auto session = session_.lock()) {
      session->ForceClose();
    }
  }

  void SendError(int status) {
    HttpResponse response;
    response.SetStatus(status);
    response.SetCloseConnection(true);
    response.SetBody("bad request\n");

    if (auto session = session_.lock()) {
      session->Send(response.ToString());
    }
  }

  void ShutdownSession() {
    closed_ = true;
    CancelIdleTimer();

    if (auto session = session_.lock()) {
      session->Shutdown();
    }
  }

  HttpServer* server_;
  HttpRequestParser parser_;
  std::weak_ptr<SessionState> self_;
  std::weak_ptr<HttpSession> session_;
  EventLoop* loop_;
  EventLoop::TimerId idle_timer_id_;
  bool closed_;
  bool close_after_reply_;
};

HttpServer::HttpServer(EventLoop* loop, const AnyAddress& listen_addr,
                       std::string name)
    : HttpServer(loop, std::unique_ptr<HttpTransport>(new TcpServerTransport(
                           loop, listen_addr, std::move(name)))) {}

HttpServer::HttpServer(EventLoop* loop,
                       std::unique_ptr<HttpTransport> transport)
    : loop_(loop), keep_alive_timeout_(60.0), transport_(std::move(transport)) {
  loop_->AssertInLoopThread();

  transport_->SetSessionCallback(
      [this](const HttpSessionPtr& session) { OnSession(session); });
}

HttpServer::~HttpServer() { loop_->AssertInLoopThread(); }

void HttpServer::SetThreadNum(int num_threads) {
  transport_->SetThreadNum(num_threads);
}

Status HttpServer::Start() { return transport_->Start(); }

HttpServer::Stats HttpServer::GetStats() const {
  Stats stats;
  stats.requests = requests_.load();
  stats.protocol_errors = protocol_errors_.load();
  stats.idle_closes = idle_closes_.load();
  stats.send_failures = send_failures_.load();
  stats.closed_sessions = closed_sessions_.load();
  return stats;
}

void HttpServer::OnSession(const HttpSessionPtr& session) {
  auto state = std::make_shared<SessionState>(this, session);
  session->SetMessageCallback(
      [state](Buffer& buf, Timestamp ts) { state->OnMessage(buf, ts); });
  session->SetCloseCallback([state]() { state->OnClose(); });
  state->Start(state);
}

}  // namespace mgkl
