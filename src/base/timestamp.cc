#include "mgkl/base/timestamp.h"

#include <sys/time.h>
#include <time.h>

namespace mgkl {

Timestamp::Timestamp() : micro_seconds_since_epoch_(0) {}

Timestamp::Timestamp(int64_t micro_seconds_since_epoch)
    : micro_seconds_since_epoch_(micro_seconds_since_epoch) {}

Timestamp Timestamp::Now() {
  struct timeval tv;
  gettimeofday(&tv, NULL);
  int64_t micro_seconds_since_epoch =
      static_cast<int64_t>(tv.tv_sec) * kMicroSecondsPerSecond + tv.tv_usec;
  return Timestamp(micro_seconds_since_epoch);
}

std::string Timestamp::ToString() const {
  char str[128] = {0};
  time_t seconds_since_epoch =
      static_cast<time_t>(micro_seconds_since_epoch_ / kMicroSecondsPerSecond);
  struct tm tm_buf;
  struct tm* tm_time = localtime_r(&seconds_since_epoch, &tm_buf);

  if (tm_time == nullptr) {
    return "<invalid timestamp>";
  }

  snprintf(str, sizeof(str) / sizeof(char), "%4d/%02d/%02d %02d:%02d:%02d",
           tm_time->tm_year + 1900, tm_time->tm_mon + 1, tm_time->tm_mday,
           tm_time->tm_hour, tm_time->tm_min, tm_time->tm_sec);

  return str;
}

}  // namespace mgkl
