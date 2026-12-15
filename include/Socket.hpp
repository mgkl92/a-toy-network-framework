#pragma once

#include "AnyAddress.hpp"
#include "NonCopyable.hpp"

#include <errno.h>
#include <unistd.h>

namespace mgkl {

class AnyAddress;

// 可安全重试的 errno（水平触发下等待下次事件即可）
inline bool isRetryableErrno(int e) {
    return e == EAGAIN || e == EWOULDBLOCK || e == EINTR;
}

// 通用文件描述符守卫：仅负责生命周期，不含 socket 语义
// （与 Socket 区分：Socket 管理的是网络套接字）
class ScopedFd: NonCopyable {
public:
    explicit ScopedFd(int fd): fd_(fd) {}

    ~ScopedFd() {
        if (fd_ >= 0) {
            ::close(fd_);
        }
    }

    int fd() const {
        return fd_;
    }

private:
    const int fd_;
};

// 管理 TCP 连接对应的 sockfd 的生命周期
class Socket: NonCopyable {
public:
    explicit Socket(int sockfd):
        sockfd_(sockfd) {}

    ~Socket();

    int fd() const {
        return sockfd_;
    }

    // 绑定 sockfd
    void bindAddress(const AnyAddress & localaddr);

    void listen();

    // 接受连接
    int accept(AnyAddress * peeraddr);

    // 设置半关闭状态
    void shutdownWrite();

    // 设置 Nagel 算法
    void setTcpNoDelay(bool on);

    // 地址复用
    void setReuseAddr(bool on);

    // 端口复用
    void setResuePort(bool on);

    // 长连接
    void setKeepAlive(bool on);

private:
    const int sockfd_;
};

}  // namespace mgkl
