#include "LogFile.hpp"

#include <sys/stat.h>
#include <ctime>

namespace mgkl {

LogFile::LogFile(const std::string & dir, const std::string & basename, int64_t maxBytes):
    dir_(dir),
    basename_(basename),
    maxBytes_(maxBytes),
    writtenBytes_(0),
    fp_(nullptr) {
    openNewFile();
}

LogFile::~LogFile() {
    if (fp_) {
        ::fclose(fp_);
        fp_ = nullptr;
    }
}

std::string LogFile::formatFileName(Timestamp when) {
    time_t secs = static_cast<time_t>(when.microSecondsSinceEpoch() / Timestamp::kMicroSecondsPerSecond);
    struct tm t;
    ::localtime_r(&secs, &t);

    char stamp[32] = { 0 };
    ::strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", &t);

    std::string name = dir_ + "/" + basename_ + "." + stamp + ".log";

    // 同一秒内多次滚动时加序号，避免覆盖
    struct stat st;
    int seq = 1;

    while (::stat(name.c_str(), &st) == 0) {
        name = dir_ + "/" + basename_ + "." + stamp + "." + std::to_string(seq++) + ".log";
    }

    return name;
}

void LogFile::openNewFile() {
    currentPath_ = formatFileName(Timestamp::now());
    fp_ = ::fopen(currentPath_.c_str(), "ae");  // e = O_CLOEXEC

    if (fp_ == nullptr) {
        currentPath_.clear();
    }

    writtenBytes_ = 0;
}

void LogFile::append(const char * line, size_t len) {
    std::lock_guard<std::mutex> lock(mutex_);

    if (fp_ == nullptr) {
        return;
    }

    writtenBytes_ += static_cast<int>(::fwrite(line, 1, len, fp_));

    if (static_cast<int64_t>(writtenBytes_) >= maxBytes_) {
        ::fclose(fp_);
        openNewFile();
    }
}

void LogFile::flush() {
    std::lock_guard<std::mutex> lock(mutex_);

    if (fp_) {
        ::fflush(fp_);
    }
}

void LogFile::roll() {
    std::lock_guard<std::mutex> lock(mutex_);

    if (fp_) {
        ::fclose(fp_);
    }

    openNewFile();
}

}  // namespace mgkl
