#include "channel.h"

#include <sys/epoll.h>

#include "event_loop.h"
#include "logger.h"

namespace mgkl {

// 空事件
const int Channel::kNoneEvent = 0;

// （紧急）读事件
const int Channel::kReadEvent = (EPOLLIN | EPOLLPRI);

// 写事件
const int Channel::kWriteEvent = EPOLLOUT;

Channel::Channel(EventLoop* loop, int fd)
    : loop_(loop), fd_(fd), events_(0), revents_(0), index_(-1), tied_(false) {}

Channel::~Channel() {}

void Channel::Tie(const std::shared_ptr<void>& obj) {
  tie_ = obj;
  tied_ = true;
}

void Channel::Update() {
  loop_->AssertInLoopThread();
  loop_->UpdateChannel(this);
}

void Channel::Remove() {
  loop_->AssertInLoopThread();
  loop_->RemoveChannel(this);
}

void Channel::HandleEvent(Timestamp receive_time) {
  loop_->AssertInLoopThread();

  if (tied_) {
    // 将 weak_ptr 提升为 shared_ptr
    std::shared_ptr<void> guard = tie_.lock();
    if (guard) {
      HandleEventWithGuard(receive_time);
    }
  } else {
    HandleEventWithGuard(receive_time);
  }
}

void Channel::HandleEventWithGuard(Timestamp receive_time) {
  LOG_INFO("channel handleEvent revents:%d\n", revents_);

  // shutdown
  if ((revents_ & EPOLLHUP) && !(revents_ & EPOLLIN)) {
    if (close_callback_) {
      close_callback_();
    }
  }

  // error
  if (revents_ & EPOLLERR) {
    if (error_callback_) {
      error_callback_();
    }
  }

  // read
  if (revents_ & (EPOLLIN | EPOLLPRI)) {
    if (read_callback_) {
      read_callback_(receive_time);
    }
  }

  // write
  if (revents_ & EPOLLOUT) {
    if (write_callback_) {
      write_callback_();
    }
  }
}

}  // namespace mgkl
