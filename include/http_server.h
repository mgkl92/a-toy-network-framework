#ifndef MGKL_INCLUDE_HTTP_SERVER_H_
#define MGKL_INCLUDE_HTTP_SERVER_H_

#include <chrono>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "any_address.h"
#include "event_loop.h"
#include "http_codec.h"
#include "http_request.h"
#include "http_response.h"
#include "http_transport.h"
#include "non_copyable.h"

namespace mgkl {

// HTTP/1.1 服务器：HttpCodec 负责消息边界，本类负责路由、keep-alive、
// pipelining 顺序响应与空闲连接回收；传输由 HttpTransport 注入。
// 线程契约：构造/析构/start 在 EventLoop 线程；handler 在连接所属 IO 线程。
class HttpServer : NonCopyable {
 public:
  using Handler = std::function<void(const HttpRequest&, HttpResponse*)>;

  HttpServer(EventLoop* loop, const AnyAddress& listen_addr, std::string name);

  // TLS/自定义传输入口：transport 生命周期归 HttpServer
  HttpServer(EventLoop* loop, std::unique_ptr<HttpTransport> transport);

  ~HttpServer();

  void SetThreadNum(int num_threads);

  void SetHttpCallback(const Handler& handler) { handler_ = handler; }

  // <=0 关闭空闲回收
  void SetKeepAliveTimeout(double seconds) { keep_alive_timeout_ = seconds; }

  void Start();

  AnyAddress ListenAddress() const { return transport_->ListenAddress(); }

 private:
  void OnConnection(const TcpConnectionPtr& conn);
  void OnMessage(const TcpConnectionPtr& conn, Buffer* buf,
                 Timestamp receive_time);
  void CheckIdle();
  void SendError(const TcpConnectionPtr& conn, int status);

  struct PeerState {
    std::weak_ptr<TcpConnection> conn;
    std::chrono::steady_clock::time_point last_active;
  };

  EventLoop* loop_;
  HttpCodec codec_;
  Handler handler_;
  double keep_alive_timeout_;
  EventLoop::TimerId idle_timer_id_;
  std::mutex mutex_;
  std::unordered_map<const TcpConnection*, PeerState> peers_;
  std::unique_ptr<HttpTransport> transport_;
};

}  // namespace mgkl

#endif  // MGKL_INCLUDE_HTTP_SERVER_H_
