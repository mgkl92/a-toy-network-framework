#ifndef MGKL_INCLUDE_LOGGER_H_
#define MGKL_INCLUDE_LOGGER_H_

#include <atomic>
#include <functional>
#include <mutex>
#include <string>

#include "non_copyable.h"

namespace mgkl {

// 定义日志输出宏
// do {} while(0) 可避免在使用宏函数时发生错误
// do while 循环能保证循环体至少执行一次
// do {} while(0) 保证循环体只执行一次
// 级别直接作为参数传入，避免“先 setLogLevel 再 log”的跨线程串扰
#define LOG_INFO(logmsgFormat, ...)                   \
  do {                                                \
    mgkl::Logger& logger = mgkl::Logger::Instance();  \
    char buf[1024] = {0};                             \
    snprintf(buf, 1024, logmsgFormat, ##__VA_ARGS__); \
    logger.Log(buf, mgkl::kInfo);                     \
  } while (0)

#define LOG_ERROR(logmsgFormat, ...)                  \
  do {                                                \
    mgkl::Logger& logger = mgkl::Logger::Instance();  \
    char buf[1024] = {0};                             \
    snprintf(buf, 1024, logmsgFormat, ##__VA_ARGS__); \
    logger.Log(buf, mgkl::kError);                    \
  } while (0)

#define LOG_FATAL(logmsgFormat, ...)                  \
  do {                                                \
    mgkl::Logger& logger = mgkl::Logger::Instance();  \
    char buf[1024] = {0};                             \
    snprintf(buf, 1024, logmsgFormat, ##__VA_ARGS__); \
    logger.Log(buf, mgkl::kFatal);                    \
  } while (0)

// 控制 DEBUG 日志信息的输出
#ifdef MUDEBUG
#define LOG_DEBUG(logmsgFormat, ...)                  \
  do {                                                \
    mgkl::Logger& logger = mgkl::Logger::Instance();  \
    char buf[1024] = {0};                             \
    snprintf(buf, 1024, logmsgFormat, ##__VA_ARGS__); \
    logger.Log(buf, mgkl::kDebug);                    \
  } while (0)
#else
#define LOG_DEBUG(logmsgFormat, ...)
#endif

// 定义日志级别（数值即严重程度，用于阈值过滤）
enum LogLevel { kDebug = 0, kInfo, kError, kFatal };

class Logger : NonCopyable {
 public:
  // sink(immediate): immediate=true 时要求立刻可见（FATAL 前）
  using Sink = std::function<void(const char* line, int len, bool immediate)>;

  // 独立实例可注入；阈值/sink 为实例状态
  explicit Logger(int threshold = kInfo);

  ~Logger() = default;

  static Logger& Instance();

  // 启动期设置一次；传 nullptr 恢复默认 stdout（FATAL 例外：始终同步写 stderr）
  void SetSink(Sink sink);

  // 实例级阈值
  void SetLevel(int level) { threshold_ = level; }
  int Level() const { return threshold_.load(); }

  // 兼容宏/默认 logger 的静态入口：转发到 Instance()
  static void SetThreshold(int level);
  static int Threshold();

  void Log(std::string mgs, int level);

  static void DefaultSink(const char* line, int len, bool immediate);

 private:
  std::atomic<int> threshold_;

  std::mutex sink_mutex_;
  Sink sink_;
};

}  // namespace mgkl

#endif  // MGKL_INCLUDE_LOGGER_H_
