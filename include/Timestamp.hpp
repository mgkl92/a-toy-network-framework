#pragma once

#include <string>

namespace mgkl {


class Timestamp {
public:
    static constexpr int64_t kMicroSecondsPerSecond = 1000 * 1000;

    Timestamp();
    explicit Timestamp(int64_t microSecondsSinceEpoch);
    static Timestamp now();
    std::string toString() const;

    int64_t microSecondsSinceEpoch() const {
        return microSecondsSinceEpoch_;
    }

    bool valid() const {
        return microSecondsSinceEpoch_ > 0;
    }

private:
    int64_t microSecondsSinceEpoch_;
};

}  // namespace mgkl
