#include "Timestamp.hpp"

#include <sys/time.h>
#include <time.h>

namespace mgkl {

Timestamp::Timestamp():
    microSecondsSinceEpoch_(0) {}

Timestamp::Timestamp(int64_t microSecondsSinceEpoch):
    microSecondsSinceEpoch_(microSecondsSinceEpoch) {
}

Timestamp Timestamp::now() {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    int64_t microSecondsSinceEpoch =
        static_cast<int64_t>(tv.tv_sec) * kMicroSecondsPerSecond + tv.tv_usec;
    return Timestamp(microSecondsSinceEpoch);
}

std::string Timestamp::toString() const {
    char str[128] = { 0 };
    time_t secondsSinceEpoch =
        static_cast<time_t>(microSecondsSinceEpoch_ / kMicroSecondsPerSecond);
    struct tm tm_buf;
    struct tm * tm_time = localtime_r(&secondsSinceEpoch, &tm_buf);

    if (tm_time == nullptr) {
        return "<invalid timestamp>";
    }

    snprintf(str,
             sizeof(str) / sizeof(char),
             "%4d/%02d/%02d %02d:%02d:%02d",
             tm_time->tm_year + 1900,
             tm_time->tm_mon + 1,
             tm_time->tm_mday,
             tm_time->tm_hour,
             tm_time->tm_min,
             tm_time->tm_sec);

    return str;
}

}  // namespace mgkl
