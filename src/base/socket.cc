#include "mgkl/base/socket.h"

#include <asm-generic/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#include "mgkl/base/any_address.h"
#include "mgkl/log/logger.h"

namespace mgkl {

Socket::~Socket() { ::close(sockfd_); }

Status Socket::BindAddress(const AnyAddress& local_addr) {
  if (0 !=
      ::bind(sockfd_, local_addr.GetSockAddr(), local_addr.SockAddrLen())) {
    return Status::Failure(ErrorCode::kBind, errno);
  }

  return Status::Success();
}

Status Socket::Listen() {
  if (0 != ::listen(sockfd_, 1024)) {
    return Status::Failure(ErrorCode::kListen, errno);
  }

  return Status::Success();
}

int Socket::Accept(AnyAddress* peer_addr) {
  sockaddr_storage addr;
  socklen_t len = sizeof(addr);

  ::memset(&addr, 0, sizeof(addr));

  int connfd =
      ::accept4(sockfd_, (sockaddr*)&addr, &len, SOCK_NONBLOCK | SOCK_CLOEXEC);
  if (connfd >= 0) {
    peer_addr->SetSockAddr(addr);
  }

  return connfd;
}

void Socket::ShutdownWrite() {
  if (::shutdown(sockfd_, SHUT_WR) < 0) {
    LOG_ERROR("shutdownWrite error");
  }
}

void Socket::SetTcpNoDelay(bool on) {
  int optval = on ? 1 : 0;
  ::setsockopt(sockfd_, IPPROTO_TCP, TCP_NODELAY, &optval, sizeof(optval));
}

void Socket::SetReuseAddr(bool on) {
  int optval = on ? 1 : 0;
  ::setsockopt(sockfd_, SOL_SOCKET, SO_REUSEADDR, &optval, sizeof(optval));
}

void Socket::SetResuePort(bool on) {
  int optval = on ? 1 : 0;
  ::setsockopt(sockfd_, SOL_SOCKET, SO_REUSEPORT, &optval, sizeof(optval));
}

void Socket::SetKeepAlive(bool on) {
  int optval = on ? 1 : 0;
  ::setsockopt(sockfd_, SOL_SOCKET, SO_KEEPALIVE, &optval, sizeof(optval));
}

}  // namespace mgkl
