#ifndef MGKL_NET_TCP_CLIENT_H_
#define MGKL_NET_TCP_CLIENT_H_

#include <atomic>
#include <memory>
#include <string>

#include "mgkl/base/any_address.h"
#include "mgkl/base/non_copyable.h"
#include "mgkl/net/callbacks.h"
#include "mgkl/net/connector.h"

namespace mgkl {

class EventLoop;
class TcpConnection;

// 出站 TCP 客户端。生命周期约定同 TcpServer：
// 在 loop 所在线程构造与销毁
class TcpClient : NonCopyable {
 public:
  TcpClient(EventLoop* loop, const AnyAddress& server_addr, std::string name);

  // serverName 支持 "1.2.3.4:80"、"[::1]:80"、"example.com:80"
  TcpClient(EventLoop* loop, const std::string& server_name, std::string name);

  ~TcpClient();

  void Connect();

  void Disconnect();

  void EnableRetry() { retry_ = true; }

  bool Connected() const;

  // 仅可在 loop 线程使用
  const TcpConnectionPtr& Connection() const { return conn_ptr_; }

  void SetConnectionCallback(const ConnectionCallback& cb) {
    connection_callback_ = cb;
  }

  void SetMessageCallback(const MessageCallback& cb) { message_callback_ = cb; }

  void SetWriteCompleteCallback(const WriteCompleteCallback& cb) {
    write_complete_callback_ = cb;
  }

 private:
  void NewConnection(int sockfd, const AnyAddress& peer_addr);
  void RemoveConnection(const TcpConnectionPtr& conn);
  void RemoveConnectionInLoop(const TcpConnectionPtr& conn);

  EventLoop* loop_;
  const std::string name_;
  std::shared_ptr<Connector> connector_;
  bool retry_;
  bool b_stop_flag_ = false;    // 析构中：不再自动重连
  std::atomic_bool connected_;  // 用户线程可读
  int connection_count_;
  TcpConnectionPtr conn_ptr_;

  ConnectionCallback connection_callback_;
  MessageCallback message_callback_;
  WriteCompleteCallback write_complete_callback_;
};

}  // namespace mgkl

#endif  // MGKL_NET_TCP_CLIENT_H_
