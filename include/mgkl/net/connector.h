#ifndef MGKL_NET_CONNECTOR_H_
#define MGKL_NET_CONNECTOR_H_

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <thread>

#include "mgkl/base/any_address.h"
#include "mgkl/base/non_copyable.h"
#include "mgkl/reactor/channel.h"

namespace mgkl {

class EventLoop;

// 出站 TCP 连接：非阻塞 connect + EPOLLOUT/SO_ERROR 判定 + 失败定时重试
// 数字地址直接连接；host:port 名称解析放到独立线程（getaddrinfo 会阻塞）
// 生命周期约定：随 TcpClient 以 shared_ptr 持有，重试定时器持有自身引用
class Connector : NonCopyable, public std::enable_shared_from_this<Connector> {
 public:
  using NewConnectionCallback =
      std::function<void(int sockfd, const AnyAddress&)>;

  Connector(EventLoop* loop, const AnyAddress& server_addr,
            const std::string& name);

  // hostAndPort: "1.2.3.4:80" / "[::1]:80" / "example.com:80"（名称走解析线程）
  Connector(EventLoop* loop, const std::string& host_and_port,
            const std::string& name);

  ~Connector();

  void SetNewConnectionCallback(const NewConnectionCallback& cb) {
    new_connection_callback_ = cb;
  }

  void Start();

  void Restart();

  bool IsValid() const { return valid_; }

  // 可在任意线程调用；loop 必须存活到 Connector 销毁。
  // 看门狗取消与在途 fd 关闭在 loop 线程完成
  void Stop();

 private:
  static constexpr double kConnectTimeoutSec = 30.0;

  enum State { kDisconnected, kConnecting, kConnected };

  void StartInLoop();
  void StopInLoop();
  void Connecting();
  void HandleWrite();
  void HandleError();
  // 摘除 channel 并返回其 fd（所有权移交调用方）
  int RemoveAndResetChannel();
  // 取消 kConnecting 看门狗并清零 id
  void CancelConnectTimeout();
  // 关闭在途连接 fd（仅 kConnecting 阶段；回调栈内安全，不析构 Channel）
  void CloseConnectingChannel();
  // 连接失败收口：取消看门狗、回收并关闭 fd、进入重试
  void FailConnect();
  void Retry();
  void StartResolveThread();

  EventLoop* loop_;
  const std::string name_;
  bool valid_ = true;
  std::string host_name_;  // 非空表示需要 DNS
  uint16_t host_port_;
  AnyAddress server_addr_;  // host 模式下由解析线程回填
  std::atomic_bool
      active_;  // start/stop 可能来自非 loop 线程（TcpClient 契约外仍保守处理）
  std::atomic_bool retrying_;
  State state_;
  // 作废在途 DNS 结果：stop/restart/新解析递增，回调只认自己那一代
  uint64_t resolve_generation_ = 0;
  std::unique_ptr<Channel> channel_;
  NewConnectionCallback new_connection_callback_;
  uint64_t connect_timeout_id_ = 0;  // kConnecting 看门狗
};

}  // namespace mgkl

#endif  // MGKL_NET_CONNECTOR_H_
