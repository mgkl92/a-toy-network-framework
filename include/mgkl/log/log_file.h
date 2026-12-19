#ifndef MGKL_LOG_LOG_FILE_H_
#define MGKL_LOG_LOG_FILE_H_

#include <mutex>
#include <string>

#include "mgkl/base/non_copyable.h"
#include "mgkl/base/timestamp.h"

namespace mgkl {

// 日志落盘器：按大小自动滚动 + 可外部触发的按天滚动（时间轮的第一个库内消费者）
// 文件命名：basename.YYYYMMDD-HHMMSS[.seq].log
class LogFile : NonCopyable {
 public:
  LogFile(const std::string& dir, const std::string& basename,
          int64_t max_bytes = 256 * 1024 * 1024);

  ~LogFile();

  void Append(const char* line, size_t len);

  // sync=true 时额外 fsync（掉电持久性）；默认只 fflush 到 OS
  void Flush(bool sync = false);

  // 强制滚动到新文件（按天回调用）
  void Roll();

  int64_t MaxBytes() const { return max_bytes_; }

 private:
  std::string FormatFileName(Timestamp when);

  void OpenNewFile();

  std::mutex mutex_;
  const std::string dir_;
  const std::string basename_;
  const int64_t max_bytes_;
  int written_bytes_;
  FILE* fp_;
  std::string current_path_;
};

}  // namespace mgkl

#endif  // MGKL_LOG_LOG_FILE_H_
