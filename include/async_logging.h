#ifndef MGKL_INCLUDE_ASYNC_LOGGING_H_
#define MGKL_INCLUDE_ASYNC_LOGGING_H_

#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "log_file.h"
#include "non_copyable.h"

namespace mgkl {

class EventLoop;

// muduo 风格异步日志：前台线程把日志行写进当前缓冲，
// 专用后端线程在缓冲满或 3s 超时后 swap 出来批量落盘
class AsyncLogging : NonCopyable {
 public:
  AsyncLogging(const std::string& dir, const std::string& basename,
               int64_t max_bytes = 256 * 1024 * 1024);

  ~AsyncLogging();

  void Start();

  // 停止并冲刷全部缓冲
  void Stop();

  // 任意线程可调
  void Append(const char* line, size_t len);

  // 按天滚动：由指定 loop 的墙钟定时器驱动（loop 线程调用）
  void EnableDailyRoll(EventLoop* loop);

  bool Running() const { return running_; }

 private:
  void ThreadFunc();

  static constexpr size_t kFrontBufferBytes = 4 * 1024;
  static constexpr size_t kLargeBufferBytes = 64 * 1024;
  static constexpr int kInitialSpares = 4;

  // shared_ptr：按天滚动定时器捕获它而非 this，AsyncLogging 先销毁也安全
  std::shared_ptr<LogFile> file_;
  std::atomic_bool running_;
  bool started_ = false;  // start() 只允许一次；由调用方保证
  std::thread thread_;

  std::mutex mutex_;
  std::condition_variable cond_full_;     // 前端 -> 后端：有满缓冲
  std::condition_variable cond_stopped_;  // stop 完成 -> 等待中的直写者
  bool stopped_;                          // 后端 tail 已冲完；由 mutex_ 保护

  std::string cur_buffer_;                  // 前端缓冲
  std::vector<std::string> done_buffers_;   // 写满待落盘
  std::vector<std::string> spare_buffers_;  // 落盘后回收复用
};

}  // namespace mgkl

#endif  // MGKL_INCLUDE_ASYNC_LOGGING_H_
