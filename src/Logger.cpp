#include "Logger.hpp"

#include "Timestamp.hpp"

#include <iostream>
#include <stdlib.h>

// 单例模式
// C++ 11 后保证静态成员变量的定义是线程安全的
Logger & Logger::instance() {
    static Logger logger;
    return logger;
}

// 设置日志级别
void Logger::setLogLevel(int level) {
    logLevel_ = level;
}

// 打印日志信息，级别由调用方直接传入（避免共享状态的跨线程串扰）
void Logger::log(std::string msg, int level) {
    std::string prefix = "";

    switch (level) {
    case INFO:
        prefix = "[INFO]";
        break;
    case ERROR:
        prefix = "[ERROR]";
        break;
    case FATAL:
        prefix = "[FATAL]";
        break;
    case DEBUG:
        prefix = "[DEBUG]";
        break;
    }

    std::cout << prefix + Timestamp::now().toString() << " : " << msg << std::endl;

    if (level == FATAL) {
        // FATAL must terminate the process; callers rely on it
        ::abort();
    }
}
