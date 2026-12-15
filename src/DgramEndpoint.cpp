#include "DgramEndpoint.hpp"
#include "Channel.hpp"
#include "EventLoop.hpp"
#include "Logger.hpp"
#include "Socket.hpp"

#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cstring>
#include <utility>

namespace mgkl {

DgramEndpoint::DgramEndpoint(EventLoop * loop, const AnyAddress & bindAddr, std::string name):
    loop_(loop), name_(std::move(name)), fd_(-1), reading_(false) {
    loop_->assertInLoopThread();

    fd_ = ::socket(bindAddr.family(), SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, IPPROTO_UDP);

    if (fd_ < 0) {
        LOG_FATAL("DgramEndpoint[%s]: socket failed errno:%d", name_.c_str(), errno);
    }

    int on = 1;
    ::setsockopt(fd_, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));

    if (::bind(fd_, bindAddr.getSockAddr(), bindAddr.sockAddrLen()) < 0) {
        int savedErrno = errno;
        ::close(fd_);
        fd_ = -1;
        LOG_FATAL("DgramEndpoint[%s]: bind %s failed errno:%d", name_.c_str(),
                  bindAddr.toIpPort().c_str(), savedErrno);
    }

    // port=0 时回读内核分配的端口
    sockaddr_storage ss;
    ::memset(&ss, 0, sizeof(ss));
    socklen_t len = sizeof(ss);

    if (::getsockname(fd_, reinterpret_cast<sockaddr *>(&ss), &len) == 0) {
        localAddr_.setSockAddr(ss);
    } else {
        LOG_ERROR("DgramEndpoint[%s]: getsockname failed errno:%d", name_.c_str(), errno);
        localAddr_ = bindAddr;
    }

    channel_.reset(new Channel(loop_, fd_));
    channel_->setReadCallback(std::bind(&DgramEndpoint::handleRead, this, std::placeholders::_1));
}

DgramEndpoint::~DgramEndpoint() {
    loop_->assertInLoopThread();

    if (channel_) {
        channel_->disableAll();
        channel_->remove();
    }

    if (fd_ >= 0) {
        ::close(fd_);
    }
}

void DgramEndpoint::start() {
    loop_->assertInLoopThread();

    if (!reading_) {
        reading_ = true;
        channel_->enableReading();
    }
}

void DgramEndpoint::setMessageCallback(const MessageCallback & cb) {
    loop_->assertInLoopThread();
    messageCallback_ = cb;
}

void DgramEndpoint::sendTo(const AnyAddress & peer, const char * data, size_t len) {
    loop_->assertInLoopThread();

    ssize_t n = ::sendto(fd_, data, len, 0, peer.getSockAddr(), peer.sockAddrLen());

    if (n < 0) {
        if (!isRetryableErrno(errno)) {
            LOG_ERROR("DgramEndpoint[%s]: sendTo %s failed errno:%d", name_.c_str(),
                      peer.toIpPort().c_str(), errno);
        }
    } else if (static_cast<size_t>(n) != len) {
        LOG_ERROR("DgramEndpoint[%s]: sendTo %s short write %zd/%zu", name_.c_str(),
                  peer.toIpPort().c_str(), n, len);
    }
}

void DgramEndpoint::handleRead(Timestamp receiveTime) {
    char buf[65536];

    for (;;) {
        sockaddr_storage ss;
        ::memset(&ss, 0, sizeof(ss));
        socklen_t len = sizeof(ss);

        ssize_t n = ::recvfrom(fd_, buf, sizeof(buf), 0, reinterpret_cast<sockaddr *>(&ss), &len);

        if (n >= 0) {
            AnyAddress peer;
            peer.setSockAddr(ss);

            if (messageCallback_) {
                messageCallback_(peer, buf, static_cast<size_t>(n), receiveTime);
            }
        } else if (isRetryableErrno(errno)) {
            break;
        } else {
            LOG_ERROR("DgramEndpoint[%s]: recvfrom failed errno:%d", name_.c_str(), errno);
            break;
        }
    }
}

}  // namespace mgkl
