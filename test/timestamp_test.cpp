#include "doctest.h"
#include "Timestamp.hpp"

#include <regex>
#include <string>

using namespace mgkl;

TEST_CASE("Timestamp default invalid, now valid") {
    Timestamp zero;
    CHECK_FALSE(zero.valid());
    CHECK(zero.microSecondsSinceEpoch() == 0);

    Timestamp now(Timestamp::now());
    CHECK(now.valid());
}

TEST_CASE("Timestamp monotonic between successive calls") {
    Timestamp a(Timestamp::now());
    Timestamp b(Timestamp::now());
    CHECK(b.microSecondsSinceEpoch() >= a.microSecondsSinceEpoch());
}

TEST_CASE("Timestamp toString format") {
    std::string s = Timestamp::now().toString();
    std::regex pattern(R"(\d{4}/\d{2}/\d{2} \d{2}:\d{2}:\d{2})");

    CHECK(std::regex_match(s, pattern));
}

TEST_CASE("Timestamp construct from epoch microseconds") {
    Timestamp t(Timestamp::kMicroSecondsPerSecond * 1000000000LL);
    CHECK(t.microSecondsSinceEpoch() == Timestamp::kMicroSecondsPerSecond * 1000000000LL);
}
