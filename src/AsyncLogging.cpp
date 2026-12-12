#include "AsyncLogging.hpp"
#include "EventLoop.hpp"
#include "Logger.hpp"

#include <chrono>

namespace mgkl {

AsyncLogging::AsyncLogging(const std::string & dir, const std::string & basename, int64_t maxBytes):
    file_(dir, basename, maxBytes), running_(false) {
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
    running_ = true;
    thread_ = std::thread(&AsyncLogging::threadFunc, this);
}

void AsyncLogging::stop() {
    running_ = false;
    condFull_.notify_all();

    if (thread_.joinable()) {
        thread_.join();
    }
}

void AsyncLogging::append(const char * line, size_t len) {
    if (!running_) {
        // stop() 之后（或从未 start）：直写文件，不丢日志
        file_.append(line, len);
        return;
    }

    std::unique_lock<std::mutex> lock(mutex_);

    if (!running_) {  // 双检：stop 与本线程交错
        lock.unlock();
        file_.append(line, len);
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

void AsyncLogging::enableDailyRoll(EventLoop * loop) {
    loop->assertInLoopThread();
    loop->runDailyAt(0, 0, 0, [this]() {
        file_.roll();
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
            file_.append(buf.data(), buf.size());
        }

        if (!batch.empty()) {
            file_.flush();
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
        file_.append(buf.data(), buf.size());
    }

    file_.flush();
}

}  // namespace mgkl
