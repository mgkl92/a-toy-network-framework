#include "mgkl/log/log_file.h"

#include <sys/stat.h>
#include <unistd.h>

#include <ctime>

namespace mgkl {

LogFile::LogFile(const std::string& dir, const std::string& basename,
                 int64_t max_bytes)
    : dir_(dir),
      basename_(basename),
      max_bytes_(max_bytes),
      written_bytes_(0),
      fp_(nullptr) {
  OpenNewFile();
}

LogFile::~LogFile() {
  if (fp_) {
    ::fclose(fp_);
    fp_ = nullptr;
  }
}

std::string LogFile::FormatFileName(Timestamp when) {
  time_t secs = static_cast<time_t>(when.MicroSecondsSinceEpoch() /
                                    Timestamp::kMicroSecondsPerSecond);
  struct tm t;
  ::localtime_r(&secs, &t);

  char stamp[32] = {0};
  ::strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", &t);

  std::string name = dir_ + "/" + basename_ + "." + stamp + ".log";

  // 同一秒内多次滚动时加序号，避免覆盖
  struct stat st;
  int seq = 1;

  while (::stat(name.c_str(), &st) == 0) {
    name = dir_ + "/" + basename_ + "." + stamp + "." + std::to_string(seq++) +
           ".log";
  }

  return name;
}

void LogFile::OpenNewFile() {
  current_path_ = FormatFileName(Timestamp::Now());
  fp_ = ::fopen(current_path_.c_str(), "ae");  // e = O_CLOEXEC

  if (fp_ == nullptr) {
    current_path_.clear();
  }

  written_bytes_ = 0;
}

void LogFile::Append(const char* line, size_t len) {
  std::lock_guard<std::mutex> lock(mutex_);

  if (fp_ == nullptr) {
    return;
  }

  written_bytes_ += static_cast<int>(::fwrite(line, 1, len, fp_));

  if (static_cast<int64_t>(written_bytes_) >= max_bytes_) {
    ::fclose(fp_);
    OpenNewFile();
  }
}

void LogFile::Flush(bool sync) {
  std::lock_guard<std::mutex> lock(mutex_);

  if (fp_) {
    ::fflush(fp_);

    if (sync) {
      ::fsync(::fileno(fp_));
    }
  }
}

void LogFile::Roll() {
  std::lock_guard<std::mutex> lock(mutex_);

  if (fp_) {
    ::fclose(fp_);
  }

  OpenNewFile();
}

}  // namespace mgkl
