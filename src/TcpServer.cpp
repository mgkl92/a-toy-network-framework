#include "TcpServer.hpp"
#include "TcpConnection.hpp"
#include "Logger.hpp"

#include <cstdio>
#include <functional>
#include <mutex>
#include <netinet/in.h>
#include <signal.h>
#include <string.h>
#include <sys/socket.h>

namespace mgkl {

static EventLoop * checkLoopNotNull(EventLoop * loop) {
    if (loop == nullptr) {
        LOG_FATAL("%s:%s:%d mainLoop is null!\n", __FILE__, __FUNCTION__, __LINE__);
    }
    return loop;
}

TcpServer::TcpServer(EventLoop * loop, const AnyAddress & listenAddr, const std::string & name, Option option):
    loop_(checkLoopNotNull(loop)),
    ipPort_(listenAddr.toIpPort()),
    name_(name),
    acceptor_(new Acceptor(loop, listenAddr, option == kReusePort)),
    threadPool_(new EventLoopThreadPool(loop, name)),
    connectionCallback_(),
    messageCallback_(),
    numThreads_(0),
    started_(0),
    nextConnId_(1) {
    acceptor_->setNewConnectionCallback(std::bind(&TcpServer::newConnection, this, std::placeholders::_1, std::placeholders::_2));
}

TcpServer::~TcpServer() {
    // connections_ 的不变式：只在 base loop 线程修改（newConnection/removeConnectionInLoop
    // 均已断言），析构也必须满足同一前提
    loop_->assertInLoopThread();

    for (auto & item : connections_) {
        TcpConnectionPtr conn(item.second);
        item.second.reset();

        // 摘除指回 *this 的裸指针回调，server 先于连接销毁也不会 UAF
        conn->setCloseCallback(CloseCallback());
        conn->getLoop()->runInLoop(std::bind(&TcpConnection::connectDestroyed, conn));
    }
}

void TcpServer::setThreadNum(int numThreads) {
    // 局部同名变量曾遮蔽成员，导致 numThreads_ 永远未初始化
    numThreads_ = numThreads;
    threadPool_->setThreadNum(numThreads_);
}

AnyAddress TcpServer::listenAddress() const {
    return acceptor_->address();
}

void TcpServer::start() {
    if (started_.fetch_add(1) == 0) {
        // MSG_NOSIGNAL covers send()/writev() paths, but sendfile(2) has no
        // MSG flag, so ignore SIGPIPE once as defense in depth
        static std::once_flag s_sigpipeOnce;
        std::call_once(s_sigpipeOnce, []() { ::signal(SIGPIPE, SIG_IGN); });

        threadPool_->start(threadInitCallback_);
        loop_->runInLoop(std::bind(&Acceptor::listen, acceptor_.get()));
    }
}

void TcpServer::newConnection(int sockfd, const AnyAddress & peerAddr) {
    loop_->assertInLoopThread();

    EventLoop * ioLoop = threadPool_->getNextLoop();

    char buf[64] = { 0 };
    snprintf(buf, sizeof buf, "-%s#%d", ipPort_.c_str(), nextConnId_);
    ++nextConnId_;

    std::string connName = name_ + buf;
    LOG_INFO("TcpServer::newConnection [%s] - new connection [%s] from %s\n", name_.c_str(), connName.c_str(), peerAddr.toIpPort().c_str());

    sockaddr_storage local;
    ::memset(&local, 0, sizeof(local));
    socklen_t addrlen = sizeof(local);
    if (::getsockname(sockfd, (sockaddr *)&local, &addrlen) < 0) {
        LOG_ERROR("sockets::getLocalAddr");
    }

    AnyAddress localAddr(local);
    TcpConnectionPtr conn(new TcpConnection(ioLoop, connName, sockfd, localAddr, peerAddr));

    connections_[connName] = conn;

    conn->setConnectionCallback(connectionCallback_);
    conn->setMessageCallback(messageCallback_);
    conn->setWriteCompleteCallback(writeCompleteCallback_);
    conn->setCloseCallback(std::bind(&TcpServer::removeConnection, this, std::placeholders::_1));

    ioLoop->runInLoop(std::bind(&TcpConnection::connectEstablished, conn));
}

void TcpServer::removeConnection(const TcpConnectionPtr & conn) {
    loop_->runInLoop(std::bind(&TcpServer::removeConnectionInLoop, this, conn));
}

void TcpServer::removeConnectionInLoop(const TcpConnectionPtr & conn) {
    loop_->assertInLoopThread();

    LOG_INFO("TcpServer::removeConnectionInLoop [%s] - connection %s\n", name_.c_str(), conn->name().c_str());

    connections_.erase(conn->name());
    EventLoop * ioLoop = conn->getLoop();
    ioLoop->queueInLoop(std::bind(&TcpConnection::connectDestroyed, conn));
}

}  // namespace mgkl
