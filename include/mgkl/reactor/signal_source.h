#ifndef MGKL_REACTOR_SIGNAL_SOURCE_H_
#define MGKL_REACTOR_SIGNAL_SOURCE_H_

#include <signal.h>

#include <functional>
#include <memory>
#include <vector>

#include "mgkl/base/non_copyable.h"
#include "mgkl/reactor/channel.h"

namespace mgkl {

class EventLoop;

// signalfd 信号通道：把信号并入 epoll 事件流（Linux-only 红利）
//
// 投递语义：信号对"未屏蔽它的任一活线程"都可投递，因此必须在创建其它
// 线程之前安装 SignalSource（子线程继承掩码），否则 SIGINT/SIGTERM 可能
// 落在未屏蔽的线程上按默认动作杀掉进程。析构时恢复本线程掩码。
// 约定：SignalSource 必须构造/析构于其 loop 所在线程
class SignalSource : NonCopyable {
 public:
  using SignalCallback = std::function<void(int sig)>;

  SignalSource(EventLoop* loop, const std::vector<int>& sigs,
               SignalCallback cb);

  ~SignalSource();

 private:
  void HandleRead();

  EventLoop* loop_;
  int fd_;
  std::unique_ptr<Channel> channel_;
  SignalCallback cb_;
  sigset_t old_mask_;  // 构造前的线程掩码，析构时恢复
};

}  // namespace mgkl

#endif  // MGKL_REACTOR_SIGNAL_SOURCE_H_
