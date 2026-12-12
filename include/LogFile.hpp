#pragma once

#include "NonCopyable.hpp"
#include "Timestamp.hpp"

#include <mutex>
#include <string>

namespace mgkl {

// 日志落盘器：按大小自动滚动 + 可外部触发的按天滚动（时间轮的第一个库内消费者）
// 文件命名：basename.YYYYMMDD-HHMMSS[.seq].log
class LogFile: NonCopyable {
public:
    LogFile(const std::string & dir, const std::string & basename,
            int64_t maxBytes = 256 * 1024 * 1024);

    ~LogFile();

    void append(const char * line, size_t len);

    void flush();

    // 强制滚动到新文件（按天回调用）
    void roll();

    int64_t maxBytes() const {
        return maxBytes_;
    }

private:
    std::string formatFileName(Timestamp when);

    void openNewFile();

    std::mutex mutex_;
    const std::string dir_;
    const std::string basename_;
    const int64_t maxBytes_;
    int writtenBytes_;
    FILE * fp_;
    std::string currentPath_;
};

}  // namespace mgkl
