#include "SignalSource.hpp"
#include "EventLoop.hpp"
#include "Socket.hpp"
#include "Logger.hpp"

#include <sys/signalfd.h>
#include <signal.h>
#include <unistd.h>

namespace mgkl {

SignalSource::SignalSource(EventLoop * loop, const std::vector<int> & sigs, SignalCallback cb):
    loop_(loop), fd_(-1), cb_(std::move(cb)), signals_(sigs) {
    loop_->assertInLoopThread();

    sigset_t mask;
    ::sigemptyset(&mask);

    for (int s : sigs) {
        ::sigaddset(&mask, s);
    }

    // 阻塞本线程（后续创建的线程继承）的常规投递，交给 signalfd
    if (::pthread_sigmask(SIG_BLOCK, &mask, nullptr) < 0) {
        LOG_FATAL("pthread_sigmask block failed errno:%d\n", errno);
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

    // 恢复掩码：否则对象销毁后信号既被屏蔽又无人读取，进程对这些信号免疫
    sigset_t mask;
    ::sigemptyset(&mask);

    for (int s : signals_) {
        ::sigaddset(&mask, s);
    }

    ::pthread_sigmask(SIG_UNBLOCK, &mask, nullptr);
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
