#pragma once

#include "NonCopyable.hpp"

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

// 定义日志级别
enum LogLevel {
    INFO,
    ERROR,
    FATAL,
    DEBUG
};

class Logger: NonCopyable {
public:
    static Logger & instance();

    // 级别由宏直接传入（跨线程不再有 set-then-read 串扰）
    void log(std::string mgs, int level);
};

}  // namespace mgkl
