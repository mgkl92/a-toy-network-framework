#ifndef MGKL_REACTOR_POLLER_H_
#define MGKL_REACTOR_POLLER_H_

#include <memory>
#include <unordered_map>
#include <vector>

#include "mgkl/base/non_copyable.h"
#include "mgkl/base/status.h"
#include "mgkl/base/timestamp.h"

namespace mgkl {

class Channel;
class EventLoop;

// 实现 I/O 多路复用的抽象 Poller 基类
class Poller {
 public:
  using ChannelList = std::vector<Channel*>;

  Poller(EventLoop* loop);

  virtual ~Poller() = default;

  virtual Timestamp Poll(int timeout_ms, ChannelList* active_channels) = 0;
  virtual void UpdateChannel(Channel* channel) = 0;
  virtual void RemoveChannel(Channel* channel) = 0;

  bool HasChannel(Channel* channel) const;

  bool Ok() const { return error_.Ok(); }

  const Status& Error() const { return error_; }

  static std::unique_ptr<Poller> NewDefaultPoller(EventLoop* loop);

 protected:
  using ChannelMap = std::unordered_map<int, Channel*>;

  // 对 Channel 封装的 fd 进行管理
  ChannelMap channels_;

  Status error_;

 private:
  // Poller 所属 EventLoop 对象
  EventLoop* owner_loop_;
};

}  // namespace mgkl

#endif  // MGKL_REACTOR_POLLER_H_
