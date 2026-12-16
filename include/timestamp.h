#ifndef MGKL_INCLUDE_TIMESTAMP_H_
#define MGKL_INCLUDE_TIMESTAMP_H_

#include <string>

namespace mgkl {

class Timestamp {
 public:
  static constexpr int64_t kMicroSecondsPerSecond = 1000 * 1000;

  Timestamp();
  explicit Timestamp(int64_t micro_seconds_since_epoch);
  static Timestamp Now();
  std::string ToString() const;

  int64_t MicroSecondsSinceEpoch() const { return micro_seconds_since_epoch_; }

  bool Valid() const { return micro_seconds_since_epoch_ > 0; }

 private:
  int64_t micro_seconds_since_epoch_;
};

}  // namespace mgkl

#endif  // MGKL_INCLUDE_TIMESTAMP_H_
