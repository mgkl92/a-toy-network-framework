#pragma once

#include "NonCopyable.hpp"

#include <atomic>
#include <functional>
#include <mutex>
#include <string>

namespace mgkl {

// 定义日志输出宏
// do {} while(0) 可避免在使用宏函数时发生错误
// do while 循环能保证循环体至少执行一次
// do {} while(0) 保证循环体只执行一次
// 级别直接作为参数传入，避免“先 setLogLevel 再 log”的跨线程串扰
#define LOG_INFO(logmsgFormat, ...)                       \
    do {                                                  \
        mgkl::Logger & logger = mgkl::Logger::instance();             \
        char buf[1024] = { 0 };                           \
        snprintf(buf, 1024, logmsgFormat, ##__VA_ARGS__); \
        logger.log(buf, mgkl::INFO);                            \
    } while (0)

#define LOG_ERROR(logmsgFormat, ...)                      \
    do {                                                  \
        mgkl::Logger & logger = mgkl::Logger::instance();             \
        char buf[1024] = { 0 };                           \
        snprintf(buf, 1024, logmsgFormat, ##__VA_ARGS__); \
        logger.log(buf, mgkl::ERROR);                           \
    } while (0)

#define LOG_FATAL(logmsgFormat, ...)                      \
    do {                                                  \
        mgkl::Logger & logger = mgkl::Logger::instance();             \
        char buf[1024] = { 0 };                           \
        snprintf(buf, 1024, logmsgFormat, ##__VA_ARGS__); \
        logger.log(buf, mgkl::FATAL);                           \
    } while (0)

// 控制 DEBUG 日志信息的输出
#ifdef MUDEBUG
#define LOG_DEBUG(logmsgFormat, ...)                      \
    do {                                                  \
        mgkl::Logger & logger = mgkl::Logger::instance();             \
        char buf[1024] = { 0 };                           \
        snprintf(buf, 1024, logmsgFormat, ##__VA_ARGS__); \
        logger.log(buf, mgkl::DEBUG);                           \
    } while (0)
#else
#define LOG_DEBUG(logmsgFormat, ...)
#endif

// 定义日志级别（数值即严重程度，用于阈值过滤）
enum LogLevel {
    DEBUG = 0,
    INFO,
    ERROR,
    FATAL
};

class Logger: NonCopyable {
public:
    // sink(immediate): immediate=true 时要求立刻可见（FATAL 前）
    using Sink = std::function<void(const char * line, int len, bool immediate)>;

    static Logger & instance();

    // 启动期设置一次；传 nullptr 恢复默认 stdout（FATAL 例外：始终同步写 stderr）
    void setSink(Sink sink);

    // 低于阈值的日志整行丢弃（含格式化前的字符串构建成本已省去，宏仍格式化一次，玩具级取舍）
    static void setThreshold(int level);
    static int threshold();

    void log(std::string mgs, int level);

    static void defaultSink(const char * line, int len, bool immediate);

private:
    Logger() = default;

    static std::atomic<int> s_threshold;

    std::mutex sinkMutex_;
    Sink sink_;
};

}  // namespace mgkl
