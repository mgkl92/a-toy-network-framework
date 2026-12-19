#ifndef MGKL_HTTP_HTTP_SERVER_H_
#define MGKL_HTTP_HTTP_SERVER_H_

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

#include "mgkl/base/any_address.h"
#include "mgkl/base/non_copyable.h"
#include "mgkl/http/http_request.h"
#include "mgkl/http/http_response.h"
#include "mgkl/http/http_session.h"
#include "mgkl/http/http_transport.h"

namespace mgkl {

class EventLoop;

// HTTP/1.1 服务器：每连接 HttpRequestParser 负责消息边界，本类负责路由、
// keep-alive、pipelining 顺序响应与空闲连接回收；传输由 HttpTransport 注入。
// 每个连接的状态集中在 SessionState 中，仅在所属连接 loop 线程访问。
// 线程契约：构造/析构/Start 在 EventLoop 线程；handler 在连接所属 IO 线程。
class HttpServer : NonCopyable {
 public:
  using Handler = std::function<void(const HttpRequest&, HttpResponse*)>;

  struct Stats {
    uint64_t requests = 0;
    uint64_t protocol_errors = 0;
    uint64_t idle_closes = 0;
    uint64_t send_failures = 0;
    uint64_t closed_sessions = 0;
  };

  HttpServer(EventLoop* loop, const AnyAddress& listen_addr, std::string name);

  // TLS/自定义传输入口：transport 生命周期归 HttpServer
  HttpServer(EventLoop* loop, std::unique_ptr<HttpTransport> transport);

  ~HttpServer();

  void SetThreadNum(int num_threads);

  void SetHttpCallback(const Handler& handler) { handler_ = handler; }

  // <=0 关闭空闲回收
  void SetKeepAliveTimeout(double seconds) { keep_alive_timeout_ = seconds; }

  Status Start();

  AnyAddress ListenAddress() const { return transport_->ListenAddress(); }

  Stats GetStats() const;

 private:
  class SessionState;

  void OnSession(const HttpSessionPtr& session);

  EventLoop* loop_;
  Handler handler_;
  double keep_alive_timeout_;
  std::unique_ptr<HttpTransport> transport_;
  std::atomic<uint64_t> requests_{0};
  std::atomic<uint64_t> protocol_errors_{0};
  std::atomic<uint64_t> idle_closes_{0};
  std::atomic<uint64_t> send_failures_{0};
  std::atomic<uint64_t> closed_sessions_{0};
};

}  // namespace mgkl

#endif  // MGKL_HTTP_HTTP_SERVER_H_
