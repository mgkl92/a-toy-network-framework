#ifndef MGKL_NET_TCP_SERVER_H_
#define MGKL_NET_TCP_SERVER_H_

#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>

#include "mgkl/base/any_address.h"
#include "mgkl/base/buffer.h"
#include "mgkl/base/non_copyable.h"
#include "mgkl/base/status.h"
#include "mgkl/net/acceptor.h"
#include "mgkl/net/callbacks.h"
#include "mgkl/net/tcp_connection.h"
#include "mgkl/reactor/event_loop.h"
#include "mgkl/reactor/event_loop_thread_pool.h"

namespace mgkl {

class TcpServer {
 public:
  using ThreadInitCallback = std::function<void(EventLoop*)>;

  enum Option {
    kNoReusePort,
    kReusePort,
  };

  TcpServer(EventLoop* loop, const AnyAddress& listen_addr,
            const std::string& name_arg, Option option = kNoReusePort);

  ~TcpServer();

  void SetThreadInitCallback(const ThreadInitCallback& cb) {
    thread_init_callback_ = cb;
  }

  void SetConnectionCallback(const ConnectionCallback& cb) {
    connection_callback_ = cb;
  }

  void SetMessageCallback(const MessageCallback& cb) { message_callback_ = cb; }

  void SetWriteCompleteCallback(const WriteCompleteCallback& cb) {
    write_complete_callback_ = cb;
  }

  void SetThreadNum(int num_threads);

  // 真实监听地址（port=0 时含内核分配端口；start() 后有效）
  AnyAddress ListenAddress() const;

  Status Start();

 private:
  void NewConnection(int sockfd, const AnyAddress& peer_addr);

  void RemoveConnection(const TcpConnectionPtr& connection);

  void RemoveConnectionInLoop(const TcpConnectionPtr& connect);

  using ConnectionMap = std::unordered_map<std::string, TcpConnectionPtr>;

  EventLoop* loop_;

  const std::string ip_port_;

  const std::string name_;

  std::unique_ptr<Acceptor> acceptor_;

  std::unique_ptr<EventLoopThreadPool> thread_pool_;

  ConnectionCallback connection_callback_;

  MessageCallback message_callback_;

  WriteCompleteCallback write_complete_callback_;

  ThreadInitCallback thread_init_callback_;

  int num_threads_;

  std::atomic_int started_;

  int next_conn_id_;

  ConnectionMap connections_;
};

}  // namespace mgkl

#endif  // MGKL_NET_TCP_SERVER_H_
