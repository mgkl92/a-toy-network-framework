#include "acceptor.h"

#include <errno.h>
#include <netinet/in.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#include "any_address.h"
#include "logger.h"
#include "socket.h"

namespace mgkl {

static int CreateNonblocking(sa_family_t family) {
  int sockfd =
      ::socket(family, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, IPPROTO_TCP);

  if (sockfd < 0) {
    LOG_FATAL("%s:%s:%d socket create fail errno:%d\n", __FILE__, __FUNCTION__,
              __LINE__, errno);
  }

  return sockfd;
}

Acceptor::Acceptor(EventLoop* loop, const AnyAddress& listen_addr,
                   bool reuseport)
    : accept_socket_(CreateNonblocking(listen_addr.Family())),
      listen_addr_(listen_addr),
      accept_channel_(loop, accept_socket_.Fd()),
      listenning_(false) {
  accept_socket_.SetReuseAddr(true);
  // reuseport 由调用方（TcpServer::Option）决定，此前被硬编码为 true
  accept_socket_.SetResuePort(reuseport);
  accept_socket_.BindAddress(listen_addr_);

  // TcpServer::start() -> Acceptor.listen()
  accept_channel_.SetReadCallback(std::bind(&Acceptor::HandleRead, this));
}

Acceptor::~Acceptor() {
  accept_channel_.DisableAll();
  accept_channel_.Remove();
}

void Acceptor::Listen() {
  listenning_ = true;
  accept_socket_.Listen();

  // port=0 时回读内核分配的端口，让服务器方能对外公布真实地址
  sockaddr_storage ss;
  socklen_t len = sizeof(ss);
  ::memset(&ss, 0, sizeof(ss));

  if (::getsockname(accept_socket_.Fd(), (sockaddr*)&ss, &len) == 0) {
    listen_addr_.SetSockAddr(ss);
  }

  // 将 Channel 注册到 Poller
  accept_channel_.EnableReading();
}

// 读事件发生 -> 新用户连接
void Acceptor::HandleRead() {
  AnyAddress peer_addr;
  int connfd = accept_socket_.Accept(&peer_addr);

  if (connfd >= 0) {
    if (new_connection_callback_) {
      // 轮询找到 Sub Reactor 唤醒并分发当前新客户端的 Channel
      new_connection_callback_(connfd, peer_addr);
    } else {
      ::close(connfd);
    }
  } else {
    // 水平触发下可重试 errno 属正常竞态，不作为错误刷屏
    if (!IsRetryableErrno(errno)) {
      LOG_ERROR("%s:%s:%d accept err:%d\n", __FILE__, __FUNCTION__, __LINE__,
                errno);
      if (errno == EMFILE) {
        LOG_ERROR("%s:%s:%d sockfd reached limit\n", __FILE__, __FUNCTION__,
                  __LINE__);
      }
    }
  }
}

}  // namespace mgkl
