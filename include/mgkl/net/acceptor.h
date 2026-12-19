#ifndef MGKL_NET_ACCEPTOR_H_
#define MGKL_NET_ACCEPTOR_H_

#include <memory>

#include "mgkl/base/non_copyable.h"
#include "mgkl/base/socket.h"
#include "mgkl/base/status.h"
#include "mgkl/reactor/channel.h"

namespace mgkl {

class EventLoop;
class AnyAddress;

// 监听 sockfd 及相关处理方法
class Acceptor : NonCopyable {
 public:
  using NewConnectionCallback =
      std::function<void(int sockfd, const AnyAddress&)>;

  Acceptor(EventLoop* loop, const AnyAddress& listen_addr, bool reuseport);

  ~Acceptor();

  // 设置回调函数
  void SetNewConnectionCallback(const NewConnectionCallback& cb) {
    new_connection_callback_ = cb;
  }

  bool Listenning() const { return listenning_; }

  // 监听本地端口
  // 在 loop 线程调用；失败时返回状态并保留 Error()
  Status Listen();

  bool Ok() const { return error_.Ok(); }

  const Status& Error() const { return error_; }

  // bind 后（含 port=0 自动分配）的真实地址
  const AnyAddress& Address() const { return listen_addr_; }

 private:
  void HandleRead();

  std::unique_ptr<Socket> accept_socket_;
  AnyAddress listen_addr_;

  // 封装 sockfd 及其感兴趣的事件和处理函数
  std::unique_ptr<Channel> accept_channel_;
  NewConnectionCallback new_connection_callback_;
  bool listenning_;
  Status error_;
};

}  // namespace mgkl

#endif  // MGKL_NET_ACCEPTOR_H_
