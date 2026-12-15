#include "Acceptor.hpp"
#include "Logger.hpp"
#include "AnyAddress.hpp"
#include "Socket.hpp"

#include <netinet/in.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <errno.h>
#include <string.h>
#include <unistd.h>

namespace mgkl {

static int createNonblocking(sa_family_t family) {
    int sockfd = ::socket(family, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, IPPROTO_TCP);

    if (sockfd < 0) {
        LOG_FATAL("%s:%s:%d socket create fail errno:%d\n", __FILE__, __FUNCTION__, __LINE__, errno);
    }

    return sockfd;
}

Acceptor::Acceptor(EventLoop * loop, const AnyAddress & listenAddr, bool reuseport):
    loop_(loop),
    acceptSocket_(createNonblocking(listenAddr.family())),
    listenAddr_(listenAddr),
    acceptChannel_(loop, acceptSocket_.fd()),
    listenning_(false) {
    acceptSocket_.setReuseAddr(true);
    // reuseport 由调用方（TcpServer::Option）决定，此前被硬编码为 true
    acceptSocket_.setResuePort(reuseport);
    acceptSocket_.bindAddress(listenAddr_);

    // TcpServer::start() -> Acceptor.listen()
    acceptChannel_.setReadCallback(std::bind(&Acceptor::handleRead, this));
}

Acceptor::~Acceptor() {
    acceptChannel_.disableAll();
    acceptChannel_.remove();
}

void Acceptor::listen() {
    listenning_ = true;
    acceptSocket_.listen();

    // port=0 时回读内核分配的端口，让服务器方能对外公布真实地址
    sockaddr_storage ss;
    socklen_t len = sizeof(ss);
    ::memset(&ss, 0, sizeof(ss));

    if (::getsockname(acceptSocket_.fd(), (sockaddr *)&ss, &len) == 0) {
        listenAddr_.setSockAddr(ss);
    }

    // 将 Channel 注册到 Poller
    acceptChannel_.enableReading();
}

// 读事件发生 -> 新用户连接
void Acceptor::handleRead() {
    AnyAddress peerAddr;
    int connfd = acceptSocket_.accept(&peerAddr);

    if (connfd >= 0) {
        if (NewConnectionCallback_) {
            // 轮询找到 Sub Reactor 唤醒并分发当前新客户端的 Channel
            NewConnectionCallback_(connfd, peerAddr);
        } else {
            ::close(connfd);
        }
    } else {
        // 水平触发下可重试 errno 属正常竞态，不作为错误刷屏
        if (!isRetryableErrno(errno)) {
            LOG_ERROR("%s:%s:%d accept err:%d\n", __FILE__, __FUNCTION__, __LINE__, errno);
            if (errno == EMFILE) {
                LOG_ERROR("%s:%s:%d sockfd reached limit\n", __FILE__, __FUNCTION__, __LINE__);
            }
        }
    }
}

}  // namespace mgkl
