#ifndef MGKL_BASE_SOCKET_H_
#define MGKL_BASE_SOCKET_H_

#include <errno.h>
#include <unistd.h>

#include "mgkl/base/any_address.h"
#include "mgkl/base/non_copyable.h"
#include "mgkl/base/status.h"

namespace mgkl {

class AnyAddress;

// 可安全重试的 errno（水平触发下等待下次事件即可）
inline bool IsRetryableErrno(int e) {
  return e == EAGAIN || e == EWOULDBLOCK || e == EINTR;
}

// 通用文件描述符守卫：仅负责生命周期，不含 socket 语义
// （与 Socket 区分：Socket 管理的是网络套接字）
class ScopedFd : NonCopyable {
 public:
  explicit ScopedFd(int fd) : fd_(fd) {}

  ~ScopedFd() {
    if (fd_ >= 0) {
      ::close(fd_);
    }
  }

  int Fd() const { return fd_; }

 private:
  const int fd_;
};

// 管理 TCP 连接对应的 sockfd 的生命周期
class Socket : NonCopyable {
 public:
  explicit Socket(int sockfd) : sockfd_(sockfd) {}

  ~Socket();

  int Fd() const { return sockfd_; }

  // 绑定 sockfd
  Status BindAddress(const AnyAddress& localaddr);

  Status Listen();

  // 接受连接
  int Accept(AnyAddress* peeraddr);

  // 设置半关闭状态
  void ShutdownWrite();

  // 设置 Nagel 算法
  void SetTcpNoDelay(bool on);

  // 地址复用
  void SetReuseAddr(bool on);

  // 端口复用
  void SetResuePort(bool on);

  // 长连接
  void SetKeepAlive(bool on);

 private:
  const int sockfd_;
};

}  // namespace mgkl

#endif  // MGKL_BASE_SOCKET_H_
