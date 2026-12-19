#ifndef MGKL_NET_DGRAM_ENDPOINT_H_
#define MGKL_NET_DGRAM_ENDPOINT_H_

#include <cstddef>
#include <functional>
#include <memory>
#include <string>

#include "mgkl/base/any_address.h"
#include "mgkl/base/non_copyable.h"
#include "mgkl/base/status.h"
#include "mgkl/base/timestamp.h"

namespace mgkl {

class Channel;
class EventLoop;

// 无连接 UDP 端点：绑定本地地址、非阻塞收包循环、按 peer 地址发送。
// 线程契约：构造/析构/start/SetMessageCallback/SendTo 均须在所属 EventLoop
// 线程调用；消息回调也在该线程触发，data 仅在回调期间有效。
// 所有收包共用一个 64 KiB 栈缓冲。
class DgramEndpoint : NonCopyable {
 public:
  using MessageCallback =
      std::function<void(const AnyAddress& peer, const char* data, size_t len,
                         Timestamp receive_time)>;

  DgramEndpoint(EventLoop* loop, const AnyAddress& bind_addr, std::string name);

  virtual ~DgramEndpoint();

  // 开始收包（幂等）；构造失败时忽略
  void Start();

  bool Ok() const { return error_.Ok(); }

  const Status& Error() const { return error_; }

  // 返回是否完整写出（不可重试错误/短写返回 false）
  bool SendTo(const AnyAddress& peer, const char* data, size_t len);

  bool SendTo(const AnyAddress& peer, const std::string& data) {
    return SendTo(peer, data.data(), data.size());
  }

  // bind 后（含 port=0 自动分配）的真实本地地址
  const AnyAddress& LocalAddress() const { return local_addr_; }

  void SetMessageCallback(const MessageCallback& cb);

 private:
  void HandleRead(Timestamp receive_time);

  EventLoop* loop_;
  const std::string name_;
  int fd_;
  AnyAddress local_addr_;
  std::unique_ptr<Channel> channel_;
  MessageCallback message_callback_;
  bool reading_;
  Status error_;
};

}  // namespace mgkl

#endif  // MGKL_NET_DGRAM_ENDPOINT_H_
