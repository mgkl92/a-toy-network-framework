#include "mgkl/log/logger.h"

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include "mgkl/base/current_thread.h"
#include "mgkl/base/timestamp.h"

namespace mgkl {

Logger::Logger(int threshold) : threshold_(threshold) {}

// 默认进程 logger（供 LOG_* 宏使用）；新代码/测试可构造独立 Logger 注入
Logger& Logger::Instance() {
  static Logger logger;
  return logger;
}

void Logger::SetThreshold(int level) { Instance().SetLevel(level); }

int Logger::Threshold() { return Instance().Level(); }

void Logger::SetSink(Sink sink) {
  std::lock_guard<std::mutex> lock(sink_mutex_);
  sink_ = std::move(sink);
}

void Logger::DefaultSink(const char* line, int len, bool immediate) {
  fwrite(line, 1, len, stdout);

  if (immediate) {
    fflush(stdout);
  }
}

void Logger::Log(std::string msg, int level) {
  if (level < threshold_.load()) {
    return;
  }

  const char* prefix = "";

  switch (level) {
    case kDebug:
      prefix = "[DEBUG]";
      break;
    case kInfo:
      prefix = "[INFO]";
      break;
    case kError:
      prefix = "[ERROR]";
      break;
    case kFatal:
      prefix = "[FATAL]";
      break;
  }

  char head[64] = {0};
  int head_len =
      ::snprintf(head, sizeof(head), "%s%s [%d:%d] ", prefix,
                 Timestamp::Now().ToString().c_str(),
                 static_cast<int>(::getpid()), current_thread::Tid());

  std::string line(head, head_len > 0 ? static_cast<size_t>(head_len) : 0);
  line += msg;

  if (!line.empty() && line.back() != '\n') {
    line.push_back('\n');
  }

  Sink sink;
  {
    std::lock_guard<std::mutex> lock(sink_mutex_);
    sink = sink_;
  }

  if (level == kFatal) {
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
    DefaultSink(line.data(), static_cast<int>(line.size()), false);
  }
}

}  // namespace mgkl
