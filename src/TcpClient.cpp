#include "TcpClient.hpp"
#include "EventLoop.hpp"
#include "Logger.hpp"
#include "TcpConnection.hpp"

#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

namespace mgkl {

TcpClient::TcpClient(EventLoop * loop, const AnyAddress & serverAddr, std::string name):
    loop_(loop), name_(std::move(name)), connector_(std::make_shared<Connector>(loop, serverAddr, name_)), retry_(false), connected_(false), connectionCount_(0) {}

TcpClient::TcpClient(EventLoop * loop, const std::string & serverName, std::string name):
    loop_(loop), name_(std::move(name)), connector_(std::make_shared<Connector>(loop, serverName, name_)), retry_(false), connected_(false), connectionCount_(0) {}

TcpClient::~TcpClient() {
    loop_->assertInLoopThread();

    bStopFlag_ = true;

    // 无论是否已连接都必须停 connector：清理 newConnection 回调可让
    // 自持引用的重试定时器在 loop 存活期内安全收尾（不再回调进 this）
    connector_->stop();
    connector_->setNewConnectionCallback(Connector::NewConnectionCallback());

    if (connPtr_) {
        TcpConnectionPtr conn = connPtr_;
        connPtr_.reset();
        conn->setCloseCallback(CloseCallback());
        conn->connectDestroyed();
    }
}

bool TcpClient::connected() const {
    // connPtr_ 是 loop 线程成员；用户线程只能读原子状态
    return connected_;
}

void TcpClient::connect() {
    connector_->setNewConnectionCallback(std::bind(&TcpClient::newConnection, this, std::placeholders::_1, std::placeholders::_2));
    connector_->start();
}

void TcpClient::disconnect() {
    connected_ = false;

    if (connPtr_) {
        connPtr_->shutdown();
    }
}

void TcpClient::newConnection(int sockfd, const AnyAddress & peerAddr) {
    loop_->assertInLoopThread();

    sockaddr_storage local;
    socklen_t len = sizeof(local);
    ::memset(&local, 0, sizeof(local));

    if (::getsockname(sockfd, (sockaddr *)&local, &len) < 0) {
        LOG_ERROR("TcpClient: getsockname failed");
    }

    ++connectionCount_;
    AnyAddress localAddr(local);
    TcpConnectionPtr conn(new TcpConnection(loop_, name_ + "#" + std::to_string(connectionCount_),
                                            sockfd, localAddr, peerAddr));

    conn->setConnectionCallback(connectionCallback_);
    conn->setMessageCallback(messageCallback_);
    conn->setWriteCompleteCallback(writeCompleteCallback_);
    conn->setCloseCallback(std::bind(&TcpClient::removeConnection, this, std::placeholders::_1));

    connPtr_ = conn;
    connected_ = true;
    conn->connectEstablished();
}

void TcpClient::removeConnection(const TcpConnectionPtr & conn) {
    loop_->runInLoop(std::bind(&TcpClient::removeConnectionInLoop, this, conn));
}

void TcpClient::removeConnectionInLoop([[maybe_unused]] const TcpConnectionPtr & conn) {
    loop_->assertInLoopThread();

    connected_ = false;
    connPtr_.reset();

    if (retry_ && !bStopFlag_ && connector_) {
        connector_->restart();
    }
}

}  // namespace mgkl
