#include "Logger.hpp"

#include "CurrentThread.hpp"
#include "Timestamp.hpp"

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

namespace mgkl {

std::atomic<int> Logger::s_threshold { INFO };

// 单例模式
// C++ 11 后保证静态成员变量的定义是线程安全的
Logger & Logger::instance() {
    static Logger logger;
    return logger;
}

void Logger::setThreshold(int level) {
    s_threshold = level;
}

int Logger::threshold() {
    return s_threshold;
}

void Logger::setSink(Sink sink) {
    std::lock_guard<std::mutex> lock(sinkMutex_);
    sink_ = std::move(sink);
}

void Logger::defaultSink(const char * line, int len, bool immediate) {
    fwrite(line, 1, len, stdout);

    if (immediate) {
        fflush(stdout);
    }
}

void Logger::log(std::string msg, int level) {
    if (level < s_threshold) {
        return;
    }

    const char * prefix = "";

    switch (level) {
    case DEBUG:
        prefix = "[DEBUG]";
        break;
    case INFO:
        prefix = "[INFO]";
        break;
    case ERROR:
        prefix = "[ERROR]";
        break;
    case FATAL:
        prefix = "[FATAL]";
        break;
    }

    char head[64] = { 0 };
    int headLen = ::snprintf(head, sizeof(head), "%s%s [%d:%d] ", prefix,
                             Timestamp::now().toString().c_str(),
                             static_cast<int>(::getpid()),
                             CurrentThread::tid());

    std::string line(head, headLen > 0 ? static_cast<size_t>(headLen) : 0);
    line += msg;

    if (!line.empty() && line.back() != '\n') {
        line.push_back('\n');
    }

    Sink sink;
    {
        std::lock_guard<std::mutex> lock(sinkMutex_);
        sink = sink_;
    }

    if (level == FATAL) {
        // 自定义 sink（如异步文件）可能尚未落盘：先交给 sink，
        // 再同步写 stderr 兜底，保证 abort 前可见
        if (sink) {
            sink(line.data(), static_cast<int>(line.size()), true);
        }

        ::fwrite(line.data(), 1, line.size(), stderr);
        ::fflush(stdout);
        ::fflush(stderr);
        // FATAL must terminate the process; callers rely on it
        ::abort();
    }

    if (sink) {
        sink(line.data(), static_cast<int>(line.size()), false);
    } else {
        defaultSink(line.data(), static_cast<int>(line.size()), false);
    }
}

}  // namespace mgkl
