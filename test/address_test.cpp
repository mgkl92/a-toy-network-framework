#include "doctest.h"
#include "AnyAddress.hpp"

using namespace mgkl;

TEST_CASE("AnyAddress IPv4 construction and formatting") {
    AnyAddress addr(8080, "192.168.1.10");

    CHECK(addr.isIPv4());
    CHECK(addr.toIp() == "192.168.1.10");
    CHECK(addr.toIpPort() == "192.168.1.10:8080");
    CHECK(addr.toPort() == 8080);
    CHECK(addr.sockAddrLen() == sizeof(sockaddr_in));
}

TEST_CASE("AnyAddress IPv6 construction and formatting") {
    AnyAddress addr(9000, "::1");

    CHECK(addr.isIPv6());
    CHECK(addr.toIp() == "::1");
    CHECK(addr.toIpPort() == "[::1]:9000");
    CHECK(addr.toPort() == 9000);
    CHECK(addr.sockAddrLen() == sizeof(sockaddr_in6));
}

TEST_CASE("AnyAddress invalid ip falls back to loopback v4") {
    AnyAddress addr(80, "not-an-ip");

    CHECK(addr.isIPv4());
    CHECK(addr.toIp() == "127.0.0.1");
}

TEST_CASE("AnyAddress default port 0 loopback") {
    AnyAddress addr(0);

    CHECK(addr.isIPv4());
    CHECK(addr.toIp() == "127.0.0.1");
}
