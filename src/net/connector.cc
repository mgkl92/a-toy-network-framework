#include "mgkl/net/connector.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include "mgkl/log/logger.h"
#include "mgkl/reactor/event_loop.h"

namespace mgkl {

namespace {

// 解析 "host:port"，IPv6 支持 [::1]:80 形式
bool SplitHostPort(const std::string& host_and_port, std::string& host,
                   uint16_t& port) {
  size_t colon;

  if (!host_and_port.empty() && host_and_port[0] == '[') {
    size_t close = host_and_port.find(']');
    colon = (close == std::string::npos) ? std::string::npos
                                         : host_and_port.find(':', close);
    host = host_and_port.substr(1, close - 1);
  } else {
    colon = host_and_port.rfind(':');
    host = host_and_port.substr(0, colon);
  }

  if (colon == std::string::npos || colon + 1 >= host_and_port.size()) {
    return false;
  }

  port = static_cast<uint16_t>(std::atoi(host_and_port.c_str() + colon + 1));
  return port != 0;
}

}  // namespace

Connector::Connector(EventLoop* loop, const AnyAddress& server_addr,
                     const std::string& name)
    : loop_(loop),
      name_(name),
      host_port_(0),
      server_addr_(server_addr),
      active_(false),
      retrying_(false),
      state_(kDisconnected) {}

Connector::Connector(EventLoop* loop, const std::string& host_and_port,
                     const std::string& name)
    : loop_(loop),
      name_(name),
      host_port_(0),
      active_(false),
      retrying_(false),
      state_(kDisconnected) {
  std::string host;
  uint16_t port = 0;

  if (!SplitHostPort(host_and_port, host, port)) {
    LOG_ERROR("Connector: cannot parse server address '%s'",
              host_and_port.c_str());
    valid_ = false;
    return;
  }

  // 数字字面量（v4/v6）直接可用；否则交给解析线程
  struct in_addr a4;
  struct in6_addr a6;

  if (::inet_pton(AF_INET, host.c_str(), &a4) == 1 ||
      ::inet_pton(AF_INET6, host.c_str(), &a6) == 1) {
    server_addr_ = AnyAddress(port, host);
  } else {
    host_name_ = host;
    host_port_ = port;
  }
}

Connector::~Connector() {
  // 注意：不 assertInLoopThread —— 解析线程可能持有最后一份引用；
  // 常规销毁路径仍是 loop 线程
  active_ = false;
}

void Connector::Start() {
  if (!valid_) {
    LOG_ERROR("Connector[%s]: start ignored, invalid server address",
              name_.c_str());
    return;
  }

  active_ = true;
  loop_->RunInLoop(std::bind(&Connector::StartInLoop, shared_from_this()));
}

void Connector::Restart() {
  loop_->AssertInLoopThread();

  if (!valid_) {
    return;
  }

  CancelConnectTimeout();
  ++resolve_generation_;  // 作废旧解析回调
  CloseConnectingChannel();
  active_ = true;
  state_ = kDisconnected;

  if (!host_name_.empty()) {
    StartResolveThread();
  } else {
    Connecting();
  }
}

void Connector::Stop() {
  active_ = false;
  // 收口必须在 loop 线程完成：取消看门狗并关闭在途 fd。
  // 捕获 self 保证排队期间 Connector 不被析构。
  loop_->RunInLoop([self = shared_from_this()]() { self->StopInLoop(); });
}

void Connector::StopInLoop() {
  loop_->AssertInLoopThread();
  active_ = false;
  CancelConnectTimeout();
  ++resolve_generation_;  // 在途 DNS 结果不再发起连接

  if (state_ == kConnecting) {
    CloseConnectingChannel();
    state_ = kDisconnected;
  }
}

void Connector::StartInLoop() {
  loop_->AssertInLoopThread();

  if (state_ != kDisconnected) {
    return;
  }

  if (!host_name_.empty()) {
    StartResolveThread();
  } else {
    Connecting();
  }
}

void Connector::StartResolveThread() {
  state_ = kConnecting;
  std::string host = host_name_;
  uint16_t port = host_port_;
  const uint64_t generation = ++resolve_generation_;
  std::weak_ptr<Connector> weak_self = shared_from_this();
  std::shared_ptr<EventLoop::Poster> poster = loop_->GetPoster();

  std::thread([weak_self, poster, host, port, generation]() {
    struct addrinfo hints{};
    struct addrinfo* res = nullptr;

    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;

    AnyAddress resolved;
    bool ok = false;

    if (::getaddrinfo(host.c_str(), nullptr, &hints, &res) == 0 && res) {
      if (res->ai_family == AF_INET) {
        auto* in = reinterpret_cast<struct sockaddr_in*>(res->ai_addr);
        in->sin_port = ::htons(port);
        resolved = AnyAddress(*reinterpret_cast<struct sockaddr_storage*>(in));
      } else if (res->ai_family == AF_INET6) {
        auto* in6 = reinterpret_cast<struct sockaddr_in6*>(res->ai_addr);
        in6->sin6_port = ::htons(port);
        resolved = AnyAddress(*reinterpret_cast<struct sockaddr_storage*>(in6));
      } else {
        resolved = AnyAddress(port, "127.0.0.1");
      }

      ok = true;
      ::freeaddrinfo(res);
    }

    auto self = weak_self.lock();

    if (!self) {
      return;
    }

    poster->Post([self, resolved, ok, host, generation]() {
      // stop/restart 已让这次解析过期
      if (generation != self->resolve_generation_) {
        return;
      }

      // stop() 可能在解析期间发生：不要再发起连接
      if (!self->active_) {
        self->state_ = kDisconnected;
        return;
      }

      self->retrying_ = false;

      if (ok) {
        self->server_addr_ = resolved;
        self->Connecting();
      } else {
        LOG_ERROR("Connector[%s]: DNS resolve failed for '%s'",
                  self->name_.c_str(), host.c_str());
        self->state_ = kDisconnected;
        self->Retry();  // 瞬时 DNS 故障也要能恢复
      }
    });
  }).detach();
}

void Connector::Connecting() {
  loop_->AssertInLoopThread();
  CancelConnectTimeout();  // 防御：任何路径进入新尝试都不留旧看门狗
  state_ = kConnecting;

  int sockfd =
      ::socket(server_addr_.Family(),
               SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, IPPROTO_TCP);

  if (sockfd < 0) {
    LOG_ERROR("Connector[%s]: socket create failed errno:%d", name_.c_str(),
              errno);
    state_ = kDisconnected;
    Retry();
    return;
  }

  // 覆盖旧 channel：失败路径为保证回调栈安全会保留已关闭 fd 的 Channel 对象
  channel_.reset(new Channel(loop_, sockfd));
  channel_->SetWriteCallback(std::bind(&Connector::HandleWrite, this));
  channel_->SetErrorCallback(std::bind(&Connector::HandleError, this));
  // 先注册 EPOLLOUT 再 connect：LT 下已连上的回环套接字也会立即报可写
  channel_->EnableWriting();

  // 对端黑洞时 connect 可能永远停在 SYN：30s 看门狗按失败处理并走重试
  connect_timeout_id_ =
      loop_->RunAfter(kConnectTimeoutSec, [self = shared_from_this()]() {
        if (self->state_ == kConnecting) {
          LOG_ERROR("Connector[%s] connect timeout\n", self->name_.c_str());
          self->FailConnect();
        }
      });

  int err =
      ::connect(sockfd, server_addr_.GetSockAddr(), server_addr_.SockAddrLen());
  LOG_INFO("Connector[%s] connecting %s, err=%d errno=%d\n", name_.c_str(),
           server_addr_.ToIpPort().c_str(), err, errno);

  if (err < 0 && errno != EINPROGRESS && errno != EINTR) {
    // 立即失败（ENETUNREACH 等）：取消看门狗、回收 fd/channel 再重试
    FailConnect();
  }
}

void Connector::HandleWrite() {
  // EPOLLERR+EPOLLOUT 可能同批到达：先到的回调已摘除 channel，
  // 重复进入必须短路，否则会对已关闭 fd 再次操作
  if (state_ != kConnecting) {
    return;
  }

  CancelConnectTimeout();
  int sockfd = RemoveAndResetChannel();
  int err = 0;
  socklen_t optlen = sizeof(err);
  if (::getsockopt(sockfd, SOL_SOCKET, SO_ERROR, &err, &optlen) < 0) {
    err = errno;
  }

  if (err == 0) {
    state_ = kConnected;
    LOG_INFO("Connector[%s] connected to %s\n", name_.c_str(),
             server_addr_.ToIpPort().c_str());

    if (new_connection_callback_) {
      // fd 所有权移交：失败路径负责 close
      new_connection_callback_(sockfd, server_addr_);
    } else {
      ::close(sockfd);
    }
  } else {
    ::close(sockfd);
    Retry();
  }
}

void Connector::HandleError() {
  if (state_ != kConnecting) {
    return;
  }

  FailConnect();
}

int Connector::RemoveAndResetChannel() {
  channel_->DisableAll();
  channel_->Remove();
  // 关键：不在回调栈内销毁 Channel 对象（handleEventWithGuard 返回后仍会
  // 读 revents_）。置 index 为 kNew 后闲置，由下次 connecting() 替换。
  return channel_->Fd();
}

void Connector::CancelConnectTimeout() {
  if (connect_timeout_id_ != 0) {
    loop_->Cancel(connect_timeout_id_);
    connect_timeout_id_ = 0;
  }
}

void Connector::CloseConnectingChannel() {
  if (state_ != kConnecting || !channel_) {
    return;
  }

  int fd = RemoveAndResetChannel();
  ::close(fd);
}

void Connector::FailConnect() {
  loop_->AssertInLoopThread();
  CancelConnectTimeout();
  CloseConnectingChannel();
  Retry();
}

void Connector::Retry() {
  state_ = kDisconnected;

  if (active_ && !retrying_ && new_connection_callback_) {
    retrying_ = true;
    loop_->RunAfter(0.5, [self = shared_from_this()]() {
      self->retrying_ = false;

      if (self->active_) {
        self->StartInLoop();
      }
    });
  }
}

}  // namespace mgkl
