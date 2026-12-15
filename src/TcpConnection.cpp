#include "TcpConnection.hpp"
#include "Logger.hpp"

#include <functional>
#include <string>
#include <assert.h>
#include <string.h>
#include <errno.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <netinet/tcp.h>
#include <sys/sendfile.h>
#include <fcntl.h>
#include <unistd.h>

namespace mgkl {

static EventLoop * checkLoopNotNull(EventLoop * loop) {
    if (!loop) {
        LOG_FATAL("%s:%s:%d mainLoop is null!\n", __FILE__, __FUNCTION__, __LINE__);
    }

    return loop;
}

TcpConnection::TcpConnection(EventLoop * loop, const std::string & name, int sockfd, const AnyAddress & localAddr, const AnyAddress & peerAddr):
    loop_(checkLoopNotNull(loop)),
    name_(name),
    state_(kConnecting),
    reading_(true),
    socket_(new Socket(sockfd)),
    channel_(new Channel(loop, sockfd)),
    localAddr_(localAddr),
    peerAddr_(peerAddr),
    highWaterMark_(64 * 1024 * 1024) {
    channel_->setReadCallback(std::bind(&TcpConnection::handleRead, this, std::placeholders::_1));
    channel_->setWriteCallback(std::bind(&TcpConnection::handleWrite, this));
    channel_->setCloseCallback(std::bind(&TcpConnection::handleClose, this));
    channel_->setErrorCallback(std::bind(&TcpConnection::handleError, this));

    LOG_INFO("TcpConnection::ctor[%s] at fd=%d\n", name_.c_str(), sockfd);

    socket_->setKeepAlive(true);
}

TcpConnection::~TcpConnection() {
    // 连接必须经历 connectDestroyed/handleClose 才能析构
    assert(state_ == kDisconnected);

    LOG_INFO("TcpConnection::dtor[%s] at fd=%d state=%d\n", name_.c_str(), channel_->fd(), (int)state_);
}

void TcpConnection::send(const std::string & buf) {
    if (state_ == kConnected) {
        if (loop_->isInLoopThread()) {
            sendInLoop(buf.c_str(), buf.size());
        } else {
            // cross-thread: the payload is copied into the lambda (the
            // caller's string may die before the loop runs it), and the
            // connection is kept alive via shared_from_this across the hop
            loop_->runInLoop([conn = shared_from_this(), msg = buf]() {
                conn->sendInLoop(msg.data(), msg.size());
            });
        }
    }
}

void TcpConnection::sendInLoop(const void * data, size_t len) {
    loop_->assertInLoopThread();

    ssize_t nwrote = 0;
    size_t remaining = len;
    bool faultError = false;

    if (state_ == kDisconnected) {
        LOG_ERROR("disconnected, give up writing");
        return;
    }

    if (!channel_->isWriting() && outputBuffer_.readableBytes() == 0) {
        nwrote = ::send(channel_->fd(), data, len, MSG_NOSIGNAL);
        if (nwrote >= 0) {
            remaining = len - nwrote;
            if (remaining == 0 && writeCompleteCallback_) {
                loop_->queueInLoop(std::bind(writeCompleteCallback_, shared_from_this()));
            }
        } else {
            nwrote = 0;
            if (errno != EWOULDBLOCK) {
                LOG_ERROR("TcpConnection::sendInLoop");
                if (errno == EPIPE || errno == ECONNRESET) // SIGPIPE RESET
                {
                    faultError = true;
                }
            }
        }
    }

    if (!faultError && remaining > 0) {
        size_t oldLen = outputBuffer_.readableBytes();
        if (oldLen + remaining >= highWaterMark_ && oldLen < highWaterMark_ && highWaterMarkCallback_) {
            loop_->queueInLoop(std::bind(highWaterMarkCallback_, shared_from_this(), oldLen + remaining));
        }

        outputBuffer_.append((char *)data + nwrote, remaining);
        if (!channel_->isWriting()) {
            channel_->enableWriting();
        }
    }
}

void TcpConnection::shutdown() {
    if (state_ == kConnected) {
        setState(kDisconnecting);
        // pin the connection across the thread hop, same policy as send()
        loop_->runInLoop([conn = shared_from_this()] {
            conn->shutdownInLoop();
        });
    }
}

void TcpConnection::shutdownInLoop() {
    loop_->assertInLoopThread();

    if (!channel_->isWriting()) {
        socket_->shutdownWrite();
    }
}

void TcpConnection::forceClose() {
    if (state_ == kConnected || state_ == kDisconnecting) {
        setState(kDisconnecting);
        loop_->runInLoop([conn = shared_from_this()] {
            conn->forceCloseInLoop();
        });
    }
}

void TcpConnection::forceCloseInLoop() {
    loop_->assertInLoopThread();

    if (state_ == kConnected || state_ == kDisconnecting) {
        handleClose();
    }
}

void TcpConnection::connectEstablished() {
    loop_->assertInLoopThread();

    setState(kConnected);
    channel_->tie(shared_from_this());
    channel_->enableReading();

    if (connectionCallback_) {
        connectionCallback_(shared_from_this());
    }
}

void TcpConnection::connectDestroyed() {
    loop_->assertInLoopThread();

    // kDisconnecting: shutdown() 已发出但 FIN/关闭事件尚未走完，服务器析构
    // 时也必须落到 kDisconnected，否则析构断言会触发
    if (state_ == kConnected || state_ == kDisconnecting) {
        setState(kDisconnected);
        channel_->disableAll();

        if (connectionCallback_) {
            connectionCallback_(shared_from_this());
        }
    }
}

void TcpConnection::handleRead(Timestamp receiveTime) {
    loop_->assertInLoopThread();

    int savedErrno = 0;
    ssize_t n = inputBuffer_.readFd(channel_->fd(), &savedErrno);

    if (n > 0) {
        if (messageCallback_) {
            messageCallback_(shared_from_this(), &inputBuffer_, receiveTime);
        } else {
            // 无消息回调时丢弃数据，避免输入缓冲无界增长
            inputBuffer_.retrieveAll();
        }
    } else if (n == 0) {
        handleClose();
    } else {
        errno = savedErrno;
        LOG_ERROR("TcpConnection::handleRead");

        handleError();
    }
}

void TcpConnection::handleWrite() {
    loop_->assertInLoopThread();

    if (!channel_->isWriting()) {
        LOG_ERROR("TcpConnection fd=%d is down, no more writing", channel_->fd());
        return;
    }

    if (outputBuffer_.readableBytes() > 0) {
        int savedErrno = 0;
        ssize_t n = outputBuffer_.writeFd(channel_->fd(), &savedErrno);

        if (n > 0) {
            outputBuffer_.retrieve(n);
        } else if (!isRetryableErrno(savedErrno)) {
            // 真实的写错误：必须停止监听 EPOLLOUT 并走关闭流程，否则会错误自旋
            LOG_ERROR("TcpConnection::handleWrite fd=%d errno=%d", channel_->fd(), savedErrno);
            pendingFileSend_.reset();
            handleClose();
            return;
        }
    }

    if (outputBuffer_.readableBytes() == 0) {
        // 输出缓冲排空后，续传排队的 sendFile 任务
        if (pendingFileSend_) {
            FileSendTask task = std::move(*pendingFileSend_);
            pendingFileSend_.reset();
            sendFileInLoop(task);
        }

        // task 若仍有剩余文件数据会重新置位 pendingFileSend_ 并保持 EPOLLOUT
        if (!pendingFileSend_ && state_ != kDisconnected) {
            channel_->disableWriting();
            if (writeCompleteCallback_) {
                loop_->queueInLoop(std::bind(writeCompleteCallback_, shared_from_this()));
            }
            if (state_ == kDisconnecting) {
                shutdownInLoop();
            }
        }
    }
}

void TcpConnection::handleClose() {
    loop_->assertInLoopThread();

    if (state_ == kDisconnected) {
        // 同一连接的多次事件（EPOLLERR + EPOLLHUP 等）可能重复触发
        return;
    }

    LOG_INFO("TcpConnection::handleClose fd=%d state=%d\n", channel_->fd(), (int)state_);

    pendingFileSend_.reset();
    setState(kDisconnected);
    channel_->disableAll();

    TcpConnectionPtr connPtr(shared_from_this());
    if (connectionCallback_) {
        connectionCallback_(connPtr);
    }
    closeCallback_(connPtr);
}

void TcpConnection::handleError() {
    int optval;
    socklen_t optlen = sizeof(optval);
    int err = 0;

    if (::getsockopt(channel_->fd(), SOL_SOCKET, SO_ERROR, &optval, &optlen) < 0) {
        err = errno;
    } else {
        err = optval;
    }

    LOG_ERROR("TcpConnection::handleError name:%s - SO_ERROR:%d\n", name_.c_str(), err);

    // 错误连接不可继续使用，按关闭流程回收
    handleClose();
}

void TcpConnection::sendFile(int fileDescriptor, off_t offset, size_t count) {
    if (!connected()) {
        LOG_ERROR("TcpConnection::sendFile - not connected");
        ::close(fileDescriptor);
        return;
    }

    // ScopedFd 持有 fd，生命周期结束时（完成/丢弃/异常）统一关闭
    FileSendTask task { std::make_shared<ScopedFd>(fileDescriptor), offset, count };

    loop_->runInLoop([conn = shared_from_this(), task]() {
        conn->sendFileInLoop(task);
    });
}

void TcpConnection::deferFileSend(const FileSendTask & task) {
    if (pendingFileSend_) {
        LOG_ERROR("TcpConnection::deferFileSend - overwrite pending file send");
    }
    pendingFileSend_ = task;
    if (!channel_->isWriting()) {
        channel_->enableWriting();
    }
}

void TcpConnection::sendFileInLoop(const FileSendTask & task) {
    loop_->assertInLoopThread();

    if (state_ != kConnected) {
        LOG_ERROR("TcpConnection::sendFileInLoop - connection not usable, drop file send");
        return;
    }

    // 输出路径被占用时排队等待，由 handleWrite 排空后驱动续传（避免忙轮询重入队）
    if (channel_->isWriting() || outputBuffer_.readableBytes() > 0) {
        deferFileSend(task);
        return;
    }

    off_t offset = task.offset;
    ssize_t n = ::sendfile(socket_->fd(), task.file->fd(), &offset, task.count);

    if (n >= 0) {
        size_t remaining = task.count - static_cast<size_t>(n);

        if (remaining == 0) {
            if (writeCompleteCallback_) {
                loop_->queueInLoop(std::bind(writeCompleteCallback_, shared_from_this()));
            }
        } else {
            // 短写：等待可写事件续传
            deferFileSend(FileSendTask { task.file, offset, remaining });
        }
    } else if (isRetryableErrno(errno)) {
        deferFileSend(FileSendTask { task.file, offset, task.count });
    } else {
        LOG_ERROR("TcpConnection::sendFileInLoop errno=%d", errno);
        if (errno == EPIPE || errno == ECONNRESET) {
            handleClose();
        }
    }
}

}  // namespace mgkl
