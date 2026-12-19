#ifndef MGKL_REACTOR_EPOLL_POLLER_H_
#define MGKL_REACTOR_EPOLL_POLLER_H_

#include <sys/epoll.h>

#include <vector>

#include "mgkl/base/timestamp.h"
#include "mgkl/reactor/poller.h"

namespace mgkl {

class Channel;

// EPoll 实现
class EPollPoller : public Poller {
 public:
  EPollPoller(EventLoop* loop);
  ~EPollPoller() override;

  Timestamp Poll(int timeout_ms, ChannelList* active_channels) override;

  void UpdateChannel(Channel* channel) override;

  void RemoveChannel(Channel* channel) override;

 private:
  // 事件数组初始大小
  static const int kInitEventListSize = 16;

  void FillActiveChannels(int num_events, ChannelList* active_channels) const;

  void Update(int operation, Channel* channel);

  using EventList = std::vector<epoll_event>;

  int epollfd_;

  EventList events_;
};

}  // namespace mgkl

#endif  // MGKL_REACTOR_EPOLL_POLLER_H_
