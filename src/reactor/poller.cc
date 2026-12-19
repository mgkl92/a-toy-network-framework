#include "mgkl/reactor/poller.h"

#include "mgkl/reactor/channel.h"

namespace mgkl {

Poller::Poller(EventLoop* loop) : owner_loop_(loop) {}

bool Poller::HasChannel(Channel* channel) const {
  auto it = channels_.find(channel->Fd());

  // it->second == channel 用于避免哈希碰撞
  return (it != channels_.end()) && it->second == channel;
}

}  // namespace mgkl
