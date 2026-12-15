#include "Connector.hpp"
#include "EventLoop.hpp"
#include "Logger.hpp"

#include <arpa/inet.h>
#include <errno.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

namespace mgkl {

namespace {

// 解析 "host:port"，IPv6 支持 [::1]:80 形式
bool splitHostPort(const std::string & hostAndPort, std::string & host, uint16_t & port) {
    size_t colon;

    if (!hostAndPort.empty() && hostAndPort[0] == '[') {
        size_t close = hostAndPort.find(']');
        colon = (close == std::string::npos) ? std::string::npos : hostAndPort.find(':', close);
        host = hostAndPort.substr(1, close - 1);
    } else {
        colon = hostAndPort.rfind(':');
        host = hostAndPort.substr(0, colon);
    }

    if (colon == std::string::npos || colon + 1 >= hostAndPort.size()) {
        return false;
    }

    port = static_cast<uint16_t>(std::atoi(hostAndPort.c_str() + colon + 1));
    return port != 0;
}

}  // namespace

Connector::Connector(EventLoop * loop, const AnyAddress & serverAddr, const std::string & name):
    loop_(loop), name_(name), hostPort_(0), serverAddr_(serverAddr), active_(false), retrying_(false), state_(kDisconnected) {}

Connector::Connector(EventLoop * loop, const std::string & hostAndPort, const std::string & name):
    loop_(loop), name_(name), hostPort_(0), active_(false), retrying_(false), state_(kDisconnected) {
    std::string host;
    uint16_t port = 0;

    if (!splitHostPort(hostAndPort, host, port)) {
        LOG_FATAL("Connector: cannot parse server address '%s'\n", hostAndPort.c_str());
    }

    // 数字字面量（v4/v6）直接可用；否则交给解析线程
    struct in_addr a4;
    struct in6_addr a6;

    if (::inet_pton(AF_INET, host.c_str(), &a4) == 1 || ::inet_pton(AF_INET6, host.c_str(), &a6) == 1) {
        serverAddr_ = AnyAddress(port, host);
    } else {
        hostName_ = host;
        hostPort_ = port;
    }
}

Connector::~Connector() {
    // 注意：不 assertInLoopThread —— 解析线程可能持有最后一份引用；
    // 常规销毁路径仍是 loop 线程
    active_ = false;
}

void Connector::start() {
    active_ = true;
    loop_->runInLoop(std::bind(&Connector::startInLoop, shared_from_this()));
}

void Connector::restart() {
    loop_->assertInLoopThread();
    cancelConnectTimeout();
    ++resolveGeneration_;  // 作废旧解析回调
    closeConnectingChannel();
    active_ = true;
    state_ = kDisconnected;

    if (!hostName_.empty()) {
        startResolveThread();
    } else {
        connecting();
    }
}

void Connector::stop() {
    active_ = false;
    // 收口必须在 loop 线程完成：取消看门狗并关闭在途 fd。
    // 捕获 self 保证排队期间 Connector 不被析构。
    loop_->runInLoop([self = shared_from_this()]() {
        self->stopInLoop();
    });
}

void Connector::stopInLoop() {
    loop_->assertInLoopThread();
    active_ = false;
    cancelConnectTimeout();
    ++resolveGeneration_;  // 在途 DNS 结果不再发起连接

    if (state_ == kConnecting) {
        closeConnectingChannel();
        state_ = kDisconnected;
    }
}

void Connector::startInLoop() {
    loop_->assertInLoopThread();

    if (state_ != kDisconnected) {
        return;
    }

    if (!hostName_.empty()) {
        startResolveThread();
    } else {
        connecting();
    }
}

void Connector::startResolveThread() {
    state_ = kConnecting;
    std::string host = hostName_;
    uint16_t port = hostPort_;
    const uint64_t generation = ++resolveGeneration_;
    auto self = shared_from_this();
    auto loopAlive = loop_->aliveFlag();

    std::thread([this, self, host, port, loopAlive, generation]() {
        struct addrinfo hints {};
        struct addrinfo * res = nullptr;

        hints.ai_family = AF_UNSPEC;
        hints.ai_socktype = SOCK_STREAM;

        AnyAddress resolved;
        bool ok = false;

        if (::getaddrinfo(host.c_str(), nullptr, &hints, &res) == 0 && res) {
            if (res->ai_family == AF_INET) {
                auto * in = reinterpret_cast<struct sockaddr_in *>(res->ai_addr);
                in->sin_port = ::htons(port);
                resolved = AnyAddress(*reinterpret_cast<struct sockaddr_storage *>(in));
            } else if (res->ai_family == AF_INET6) {
                auto * in6 = reinterpret_cast<struct sockaddr_in6 *>(res->ai_addr);
                in6->sin6_port = ::htons(port);
                resolved = AnyAddress(*reinterpret_cast<struct sockaddr_storage *>(in6));
            } else {
                resolved = AnyAddress(port, "127.0.0.1");
            }

            ok = true;
            ::freeaddrinfo(res);
        }

        // DNS 线程可能在 loop 销毁后才完成：alive 旗标兜底
        if (!*loopAlive) {
            return;
        }

        loop_->queueInLoop([self, resolved, ok, host, loopAlive, generation]() {
            if (!*loopAlive) {
                return;
            }

            // stop/restart 已让这次解析过期
            if (generation != self->resolveGeneration_) {
                return;
            }

            // stop() 可能在解析期间发生：不要再发起连接
            if (!self->active_) {
                self->state_ = kDisconnected;
                return;
            }

            self->retrying_ = false;

            if (ok) {
                self->serverAddr_ = resolved;
                self->connecting();
            } else {
                LOG_ERROR("Connector[%s]: DNS resolve failed for '%s'", self->name_.c_str(), host.c_str());
                self->state_ = kDisconnected;
                self->retry();  // 瞬时 DNS 故障也要能恢复
            }
        });
    }).detach();
}

void Connector::connecting() {
    loop_->assertInLoopThread();
    cancelConnectTimeout();  // 防御：任何路径进入新尝试都不留旧看门狗
    state_ = kConnecting;

    int sockfd = ::socket(serverAddr_.family(), SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, IPPROTO_TCP);

    if (sockfd < 0) {
        LOG_FATAL("Connector: socket create failed errno:%d\n", errno);
    }

    // 覆盖旧 channel：失败路径为保证回调栈安全会保留已关闭 fd 的 Channel 对象
    channel_.reset(new Channel(loop_, sockfd));
    channel_->setWriteCallback(std::bind(&Connector::handleWrite, this));
    channel_->setErrorCallback(std::bind(&Connector::handleError, this));
    // 先注册 EPOLLOUT 再 connect：LT 下已连上的回环套接字也会立即报可写
    channel_->enableWriting();

    // 对端黑洞时 connect 可能永远停在 SYN：30s 看门狗按失败处理并走重试
    connectTimeoutId_ = loop_->runAfter(kConnectTimeoutSec, [self = shared_from_this()]() {
        if (self->state_ == kConnecting) {
            LOG_ERROR("Connector[%s] connect timeout\n", self->name_.c_str());
            self->failConnect();
        }
    });

    int err = ::connect(sockfd, serverAddr_.getSockAddr(), serverAddr_.sockAddrLen());
    LOG_INFO("Connector[%s] connecting %s, err=%d errno=%d\n",
             name_.c_str(), serverAddr_.toIpPort().c_str(), err, errno);

    if (err < 0 && errno != EINPROGRESS && errno != EINTR) {
        // 立即失败（ENETUNREACH 等）：取消看门狗、回收 fd/channel 再重试
        failConnect();
    }
}

void Connector::handleWrite() {
    // EPOLLERR+EPOLLOUT 可能同批到达：先到的回调已摘除 channel，
    // 重复进入必须短路，否则会对已关闭 fd 再次操作
    if (state_ != kConnecting) {
        return;
    }

    cancelConnectTimeout();
    int sockfd = removeAndResetChannel();
    int err = 0;
    socklen_t optlen = sizeof(err);
    if (::getsockopt(sockfd, SOL_SOCKET, SO_ERROR, &err, &optlen) < 0) {
        err = errno;
    }

    if (err == 0) {
        state_ = kConnected;
        LOG_INFO("Connector[%s] connected to %s\n", name_.c_str(), serverAddr_.toIpPort().c_str());

        if (newConnectionCallback_) {
            // fd 所有权移交：失败路径负责 close
            newConnectionCallback_(sockfd, serverAddr_);
        } else {
            ::close(sockfd);
        }
    } else {
        ::close(sockfd);
        retry();
    }
}

void Connector::handleError() {
    if (state_ != kConnecting) {
        return;
    }

    failConnect();
}

int Connector::removeAndResetChannel() {
    channel_->disableAll();
    channel_->remove();
    // 关键：不在回调栈内销毁 Channel 对象（handleEventWithGuard 返回后仍会
    // 读 revents_）。置 index 为 kNew 后闲置，由下次 connecting() 替换。
    return channel_->fd();
}

void Connector::cancelConnectTimeout() {
    if (connectTimeoutId_ != 0) {
        loop_->cancel(connectTimeoutId_);
        connectTimeoutId_ = 0;
    }
}

void Connector::closeConnectingChannel() {
    if (state_ != kConnecting || !channel_) {
        return;
    }

    int fd = removeAndResetChannel();
    ::close(fd);
}

void Connector::failConnect() {
    loop_->assertInLoopThread();
    cancelConnectTimeout();
    closeConnectingChannel();
    retry();
}

void Connector::retry() {
    state_ = kDisconnected;

    if (active_ && !retrying_ && newConnectionCallback_) {
        retrying_ = true;
        loop_->runAfter(0.5, [self = shared_from_this()]() {
            self->retrying_ = false;

            if (self->active_) {
                self->startInLoop();
            }
        });
    }
}

}  // namespace mgkl
