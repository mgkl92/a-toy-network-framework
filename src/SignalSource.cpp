#include "SignalSource.hpp"
#include "EventLoop.hpp"
#include "Socket.hpp"
#include "Logger.hpp"

#include <sys/signalfd.h>
#include <signal.h>
#include <string.h>
#include <unistd.h>

namespace mgkl {

SignalSource::SignalSource(EventLoop * loop, const std::vector<int> & sigs, SignalCallback cb):
    loop_(loop), fd_(-1), cb_(std::move(cb)) {
    loop_->assertInLoopThread();

    sigset_t mask;
    ::sigemptyset(&mask);
    ::sigemptyset(&oldMask_);

    for (int s : sigs) {
        ::sigaddset(&mask, s);
    }

    // 阻塞本线程（后续创建的线程继承）的常规投递，交给 signalfd；
    // pthread_sigmask 返回错误码而非设置 errno
    int err = ::pthread_sigmask(SIG_BLOCK, &mask, &oldMask_);

    if (err != 0) {
        LOG_FATAL("pthread_sigmask block failed: %s\n", ::strerror(err));
    }

    fd_ = ::signalfd(-1, &mask, SFD_CLOEXEC | SFD_NONBLOCK);

    if (fd_ < 0) {
        LOG_FATAL("signalfd failed errno:%d\n", errno);
    }

    channel_.reset(new Channel(loop_, fd_));
    channel_->setReadCallback(std::bind(&SignalSource::handleRead, this));
    channel_->enableReading();
}

SignalSource::~SignalSource() {
    loop_->assertInLoopThread();

    channel_->disableAll();
    channel_->remove();
    ::close(fd_);

    // 恢复构造前的线程掩码：无条件 SIG_UNBLOCK 会破坏调用方原有的屏蔽状态，
    // 也可能让销毁后的进程对这些信号免疫
    int err = ::pthread_sigmask(SIG_SETMASK, &oldMask_, nullptr);

    if (err != 0) {
        LOG_ERROR("SignalSource: restore signal mask failed: %s", ::strerror(err));
    }
}

void SignalSource::handleRead() {
    struct signalfd_siginfo infos[16];
    ssize_t n = ::read(fd_, infos, sizeof(infos));

    if (n < 0) {
        if (!isRetryableErrno(errno)) {
            LOG_ERROR("SignalSource::handleRead read failed errno:%d", errno);
        }
        return;
    }

    const size_t count = static_cast<size_t>(n) / sizeof(struct signalfd_siginfo);

    for (size_t i = 0; i < count; ++i) {
        if (cb_) {
            cb_(static_cast<int>(infos[i].ssi_signo));
        }
    }
}

}  // namespace mgkl
