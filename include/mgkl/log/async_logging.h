#ifndef MGKL_LOG_ASYNC_LOGGING_H_
#define MGKL_LOG_ASYNC_LOGGING_H_

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "mgkl/base/non_copyable.h"
#include "mgkl/log/log_file.h"

namespace mgkl {

class EventLoop;

// muduo 风格异步日志：前台线程把日志行写进当前缓冲，
// 专用后端线程在缓冲满或 3s 超时后 swap 出来批量落盘
class AsyncLogging : NonCopyable {
 public:
  // max_pending_buffers 限制前端待落盘缓冲数量；队列满时丢弃新满缓冲并计数
  AsyncLogging(const std::string& dir, const std::string& basename,
               int64_t max_bytes = 256 * 1024 * 1024,
               size_t max_pending_buffers = 64);

  ~AsyncLogging();

  void Start();

  // 停止并冲刷全部缓冲
  void Stop();

  // 同步等待此前 Append 的日志写入并 flush；sync=true 额外 fsync
  void Flush(bool sync = false);

  // 任意线程可调
  void Append(const char* line, size_t len);

  // 按天滚动：由指定 loop 的墙钟定时器驱动（loop 线程调用）。
  // 重复调用会替换旧定时器；启用后 AsyncLogging 须在 loop 线程析构，
  // 且 loop 生命周期需覆盖 AsyncLogging，析构会自动取消该定时器。
  void EnableDailyRoll(EventLoop* loop);

  // 取消按天滚动定时器（若已启用，必须在 loop 线程调用）
  void DisableDailyRoll();

  bool Running() const { return running_; }

  // 队列满导致丢弃的字节数（有界队列下的背压/可观测性）
  uint64_t DroppedBytes() const { return dropped_bytes_.load(); }

 private:
  void ThreadFunc();

  static constexpr size_t kFrontBufferBytes = 4 * 1024;
  static constexpr size_t kLargeBufferBytes = 64 * 1024;
  static constexpr int kInitialSpares = 4;

  std::shared_ptr<LogFile> file_;
  EventLoop* roll_loop_ = nullptr;
  uint64_t roll_timer_id_ = 0;
  const size_t max_pending_buffers_;
  std::atomic_bool running_;
  std::atomic<uint64_t> dropped_bytes_{0};
  bool started_ = false;  // start() 只允许一次；由调用方保证
  std::thread thread_;

  std::mutex mutex_;
  std::condition_variable cond_full_;     // 前端 -> 后端：有满缓冲
  std::condition_variable cond_stopped_;  // stop 完成 -> 等待中的直写者
  std::condition_variable cond_flushed_;  // 后端 Flush 完成 -> 等待者
  bool stopped_;                          // 后端 tail 已冲完；由 mutex_ 保护
  bool flush_requested_ = false;
  bool flush_sync_ = false;
  uint64_t flush_generation_ = 0;
  uint64_t flushed_generation_ = 0;

  std::string cur_buffer_;                  // 前端缓冲
  std::vector<std::string> done_buffers_;   // 写满待落盘
  std::vector<std::string> spare_buffers_;  // 落盘后回收复用
};

}  // namespace mgkl

#endif  // MGKL_LOG_ASYNC_LOGGING_H_
