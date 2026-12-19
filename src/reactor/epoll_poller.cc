#include "mgkl/reactor/epoll_poller.h"

#include <assert.h>
#include <errno.h>
#include <string.h>
#include <sys/epoll.h>
#include <unistd.h>

#include "mgkl/log/logger.h"
#include "mgkl/reactor/channel.h"

namespace mgkl {

// 与 Channel 中 index_ 成员变量相关，表示 Channel 与 Poller 之间的状态
// Channel 尚未添加到 Poller（或已从 channels_ 中移除）
static const int kNew = -1;

// Channel 已经添加到 Poller
static const int kAdded = 1;

EPollPoller::EPollPoller(EventLoop* loop)
    : Poller(loop),
      epollfd_(::epoll_create1(EPOLL_CLOEXEC)),
      events_(kInitEventListSize) {
  if (epollfd_ < 0) {
    error_ = Status::Failure(ErrorCode::kEventLoopInit, errno);
  }
}

EPollPoller::~EPollPoller() {
  if (epollfd_ >= 0) {
    ::close(epollfd_);
  }
}

Timestamp EPollPoller::Poll(int timeout_ms, ChannelList* active_channels) {
  if (epollfd_ < 0) {
    return Timestamp::Now();
  }

  LOG_INFO("func=%s => fd total count:%lu\n", __FUNCTION__, channels_.size());

  int num_events = ::epoll_wait(epollfd_, &(*events_.begin()),
                                static_cast<int>(events_.size()), timeout_ms);
  int save_errno = errno;

  Timestamp now(Timestamp::Now());

  if (num_events > 0) {
    LOG_INFO("%d events happend\n", num_events);
    FillActiveChannels(num_events, active_channels);

    // 由 Poller 监听的所有事件均发生！
    if (num_events == static_cast<int>(events_.size())) {
      // 扩容
      events_.resize(events_.size() * 2);
    }
  } else if (num_events == 0) {
    // 超时
    LOG_DEBUG("%s timeout!\n", __FUNCTION__);
  } else {
    // 检查错误码是否为外部中断
    if (save_errno != EINTR) {
      errno = save_errno;
      LOG_ERROR("EPollPoller::Poll() error!");
    }
  }

  return now;
}

// updateChannel 维护 channels_ 与 epoll 注册状态的一致性：
// 当 Channel 不再关注任何事件时，执行 EPOLL_CTL_DEL 并从 channels_ 中擦除，
// 避免 map 中长期残留指向已析构对象的悬垂 Channel*
void EPollPoller::UpdateChannel(Channel* channel) {
  if (epollfd_ < 0) {
    return;
  }

  const int index = channel->Index();

  LOG_INFO("func=%s => fd=%d events=%d index=%d\n", __FUNCTION__, channel->Fd(),
           channel->Events(), index);

  if (index == kNew) {
    int fd = channel->Fd();
    channels_[fd] = channel;

    channel->SetIndex(kAdded);
    Update(EPOLL_CTL_ADD, channel);
  } else {
    assert(index == kAdded);
    int fd = channel->Fd();
    // 当前 Channel 无感兴趣事件
    if (channel->IsNoneEvent()) {
      Update(EPOLL_CTL_DEL, channel);
      channels_.erase(fd);
      channel->SetIndex(kNew);
    } else {
      // 更新感兴趣事件集合
      Update(EPOLL_CTL_MOD, channel);
    }
  }
}

void EPollPoller::RemoveChannel(Channel* channel) {
  if (epollfd_ < 0) {
    return;
  }

  int fd = channel->Fd();
  channels_.erase(fd);

  LOG_INFO("func=%s => fd=%d\n", __FUNCTION__, fd);

  int index = channel->Index();
  // 如果当前 channel 处于被监听状态，则将其删除
  if (index == kAdded) {
    Update(EPOLL_CTL_DEL, channel);
  }

  channel->SetIndex(kNew);
}

void EPollPoller::FillActiveChannels(int num_events,
                                     ChannelList* active_channels) const {
  for (int i = 0; i < num_events; ++i) {
    Channel* channel = static_cast<Channel*>(events_[i].data.ptr);
    const int epoll_events = events_[i].events;
    int revents = 0;

    if (epoll_events & (EPOLLIN | EPOLLPRI)) {
      revents |= Channel::kReadEvent;
    }

    if (epoll_events & EPOLLOUT) {
      revents |= Channel::kWriteEvent;
    }

    if (epoll_events & EPOLLHUP) {
      revents |= Channel::kCloseEvent;
    }

    if (epoll_events & EPOLLERR) {
      revents |= Channel::kErrorEvent;
    }

    channel->SetRevents(revents);
    active_channels->push_back(channel);
  }
}

void EPollPoller::Update(int operation, Channel* channel) {
  epoll_event event;

  ::memset(&event, 0, sizeof(event));

  int fd = channel->Fd();
  const int requested = channel->Events();
  int epoll_events = 0;

  if (requested & Channel::kReadEvent) {
    epoll_events |= (EPOLLIN | EPOLLPRI);
  }

  if (requested & Channel::kWriteEvent) {
    epoll_events |= EPOLLOUT;
  }

  event.events = epoll_events;
  event.data.ptr = channel;

  if (::epoll_ctl(epollfd_, operation, fd, &event) < 0) {
    if (operation == EPOLL_CTL_DEL) {
      LOG_ERROR("epoll_ctl del error:%d\n", errno);
    } else if (operation == EPOLL_CTL_ADD) {
      // 注册失败不应终结进程：回滚 poller 侧状态；
      // Channel 对象保持 kNew，后续 update 会重试（无返回值可传播，尽力而为）
      LOG_ERROR("epoll_ctl add error:%d fd:%d\n", errno, fd);
      channels_.erase(fd);
      channel->SetIndex(kNew);
    } else {
      LOG_ERROR("epoll_ctl mod error:%d fd:%d\n", errno, fd);
    }
  }
}

}  // namespace mgkl
