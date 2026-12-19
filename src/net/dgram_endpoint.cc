#include "mgkl/net/dgram_endpoint.h"

#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cstring>
#include <utility>

#include "mgkl/base/socket.h"
#include "mgkl/log/logger.h"
#include "mgkl/reactor/channel.h"
#include "mgkl/reactor/event_loop.h"

namespace mgkl {

DgramEndpoint::DgramEndpoint(EventLoop* loop, const AnyAddress& bind_addr,
                             std::string name)
    : loop_(loop), name_(std::move(name)), fd_(-1), reading_(false) {
  loop_->AssertInLoopThread();

  fd_ = ::socket(bind_addr.Family(), SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC,
                 IPPROTO_UDP);

  if (fd_ < 0) {
    error_ = Status::Failure(ErrorCode::kSocketCreate, errno);
    return;
  }

  int on = 1;
  ::setsockopt(fd_, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));

  if (::bind(fd_, bind_addr.GetSockAddr(), bind_addr.SockAddrLen()) < 0) {
    error_ = Status::Failure(ErrorCode::kBind, errno);
    ::close(fd_);
    fd_ = -1;
    return;
  }

  // port=0 时回读内核分配的端口
  sockaddr_storage ss;
  ::memset(&ss, 0, sizeof(ss));
  socklen_t len = sizeof(ss);

  if (::getsockname(fd_, reinterpret_cast<sockaddr*>(&ss), &len) == 0) {
    local_addr_.SetSockAddr(ss);
  } else {
    LOG_ERROR("DgramEndpoint[%s]: getsockname failed errno:%d", name_.c_str(),
              errno);
    local_addr_ = bind_addr;
  }

  channel_.reset(new Channel(loop_, fd_));
  channel_->SetReadCallback(
      std::bind(&DgramEndpoint::HandleRead, this, std::placeholders::_1));
}

DgramEndpoint::~DgramEndpoint() {
  loop_->AssertInLoopThread();

  if (channel_) {
    channel_->DisableAll();
    channel_->Remove();
  }

  if (fd_ >= 0) {
    ::close(fd_);
  }
}

void DgramEndpoint::Start() {
  loop_->AssertInLoopThread();

  if (!channel_) {
    return;
  }

  if (!reading_) {
    reading_ = true;
    channel_->EnableReading();
  }
}

void DgramEndpoint::SetMessageCallback(const MessageCallback& cb) {
  loop_->AssertInLoopThread();
  message_callback_ = cb;
}

bool DgramEndpoint::SendTo(const AnyAddress& peer, const char* data,
                           size_t len) {
  loop_->AssertInLoopThread();

  if (fd_ < 0) {
    return false;
  }

  const ssize_t n =
      ::sendto(fd_, data, len, 0, peer.GetSockAddr(), peer.SockAddrLen());

  if (n < 0) {
    if (!IsRetryableErrno(errno)) {
      LOG_ERROR("DgramEndpoint[%s]: SendTo %s failed errno:%d", name_.c_str(),
                peer.ToIpPort().c_str(), errno);
    }
    return false;
  }

  if (static_cast<size_t>(n) != len) {
    LOG_ERROR("DgramEndpoint[%s]: SendTo %s short write %zd/%zu", name_.c_str(),
              peer.ToIpPort().c_str(), n, len);
    return false;
  }

  return true;
}

void DgramEndpoint::HandleRead(Timestamp receive_time) {
  char buf[65536];

  for (;;) {
    sockaddr_storage ss;
    ::memset(&ss, 0, sizeof(ss));
    socklen_t len = sizeof(ss);

    ssize_t n = ::recvfrom(fd_, buf, sizeof(buf), 0,
                           reinterpret_cast<sockaddr*>(&ss), &len);

    if (n >= 0) {
      AnyAddress peer;
      peer.SetSockAddr(ss);

      if (message_callback_) {
        message_callback_(peer, buf, static_cast<size_t>(n), receive_time);
      }
    } else if (IsRetryableErrno(errno)) {
      break;
    } else {
      LOG_ERROR("DgramEndpoint[%s]: recvfrom failed errno:%d", name_.c_str(),
                errno);
      break;
    }
  }
}

}  // namespace mgkl
