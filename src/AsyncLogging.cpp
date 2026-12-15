#include "AsyncLogging.hpp"
#include "EventLoop.hpp"
#include "Logger.hpp"

#include <assert.h>

#include <chrono>

namespace mgkl {

AsyncLogging::AsyncLogging(const std::string & dir, const std::string & basename, int64_t maxBytes):
    file_(std::make_shared<LogFile>(dir, basename, maxBytes)), running_(false), stopped_(true) {
    spareBuffers_.reserve(kInitialSpares);

    for (int i = 0; i < kInitialSpares; ++i) {
        std::string buf;
        buf.reserve(kLargeBufferBytes);
        spareBuffers_.push_back(std::move(buf));
    }
}

AsyncLogging::~AsyncLogging() {
    if (running_) {
        stop();
    }
}

void AsyncLogging::start() {
    assert(!started_ && "AsyncLogging::start must be called once");
    started_ = true;
    running_ = true;

    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopped_ = false;
    }

    thread_ = std::thread(&AsyncLogging::threadFunc, this);
}

void AsyncLogging::stop() {
    running_ = false;
    condFull_.notify_all();

    if (thread_.joinable()) {
        thread_.join();
    }

    // 后端 tail 已全部落盘：唤醒 stop 期间到达的直写者，让它们排在其后
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopped_ = true;
    }

    condStopped_.notify_all();
}

void AsyncLogging::append(const char * line, size_t len) {
    {
        std::unique_lock<std::mutex> lock(mutex_);

        if (!running_) {
            // stop 进行中：等 tail 冲完再直写，避免越过已缓冲日志造成重排
            condStopped_.wait(lock, [this]() { return stopped_; });
            lock.unlock();
            file_->append(line, len);
            return;
        }

        curBuffer_.append(line, len);

        if (curBuffer_.size() >= kLargeBufferBytes) {
            doneBuffers_.push_back(std::move(curBuffer_));

            if (!spareBuffers_.empty()) {
                curBuffer_ = std::move(spareBuffers_.back());
                spareBuffers_.pop_back();
            } else {
                curBuffer_.clear();
            }

            curBuffer_.reserve(kFrontBufferBytes);
            condFull_.notify_one();
        }
    }
}

void AsyncLogging::enableDailyRoll(EventLoop * loop) {
    loop->assertInLoopThread();
    std::shared_ptr<LogFile> file = file_;
    loop->runDailyAt(0, 0, 0, [file]() {
        file->roll();
    });
}

void AsyncLogging::threadFunc() {
    while (running_) {
        std::vector<std::string> batch;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            // 3s 超时兜底冲刷，保证延迟上界
            condFull_.wait_for(lock, std::chrono::seconds(3),
                               [this]() { return !running_ || !doneBuffers_.empty(); });
            batch.swap(doneBuffers_);
        }

        for (const std::string & buf : batch) {
            file_->append(buf.data(), buf.size());
        }

        if (!batch.empty()) {
            file_->flush();
        }

        {
            std::unique_lock<std::mutex> lock(mutex_);
            for (std::string & buf : batch) {
                buf.clear();
                buf.reserve(kLargeBufferBytes);
                spareBuffers_.push_back(std::move(buf));
            }
        }
    }

    // 收尾：把剩余全部写出
    std::vector<std::string> tail;
    {
        std::unique_lock<std::mutex> lock(mutex_);
        tail.swap(doneBuffers_);

        if (!curBuffer_.empty()) {
            tail.push_back(std::move(curBuffer_));
            curBuffer_ = std::string();
        }
    }

    for (const std::string & buf : tail) {
        file_->append(buf.data(), buf.size());
    }

    file_->flush();
}

}  // namespace mgkl
