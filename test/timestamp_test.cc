#include "mgkl/base/timestamp.h"

#include <regex>
#include <string>

#include "doctest.h"

namespace mgkl {

TEST_CASE("Timestamp default invalid, now valid") {
  Timestamp zero;
  CHECK_FALSE(zero.Valid());
  CHECK(zero.MicroSecondsSinceEpoch() == 0);

  Timestamp now(Timestamp::Now());
  CHECK(now.Valid());
}

TEST_CASE("Timestamp monotonic between successive calls") {
  Timestamp a(Timestamp::Now());
  Timestamp b(Timestamp::Now());
  CHECK(b.MicroSecondsSinceEpoch() >= a.MicroSecondsSinceEpoch());
}

TEST_CASE("Timestamp toString format") {
  std::string s = Timestamp::Now().ToString();
  std::regex pattern(R"(\d{4}/\d{2}/\d{2} \d{2}:\d{2}:\d{2})");

  CHECK(std::regex_match(s, pattern));
}

TEST_CASE("Timestamp construct from epoch microseconds") {
  Timestamp t(Timestamp::kMicroSecondsPerSecond * 1000000000LL);
  CHECK(t.MicroSecondsSinceEpoch() ==
        Timestamp::kMicroSecondsPerSecond * 1000000000LL);
}
}  // namespace mgkl
