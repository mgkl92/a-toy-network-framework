#include <cstring>

#include "doctest.h"

#include "mgkl/base/any_address.h"

namespace mgkl {

TEST_CASE("AnyAddress IPv4 construction and formatting") {
  AnyAddress addr(8080, "192.168.1.10");

  CHECK(addr.IsIPv4());
  CHECK(addr.IsValid());
  CHECK(addr.ToIp() == "192.168.1.10");
  CHECK(addr.ToIpPort() == "192.168.1.10:8080");
  CHECK(addr.ToPort() == 8080);
  CHECK(addr.SockAddrLen() == sizeof(sockaddr_in));
}

TEST_CASE("AnyAddress IPv6 construction and formatting") {
  AnyAddress addr(9000, "::1");

  CHECK(addr.IsIPv6());
  CHECK(addr.ToIp() == "::1");
  CHECK(addr.ToIpPort() == "[::1]:9000");
  CHECK(addr.ToPort() == 9000);
  CHECK(addr.SockAddrLen() == sizeof(sockaddr_in6));
}

TEST_CASE("AnyAddress invalid ip falls back to loopback v4") {
  AnyAddress addr(80, "not-an-ip");

  CHECK(addr.IsIPv4());
  CHECK_FALSE(addr.IsValid());
  CHECK(addr.ToIp() == "127.0.0.1");
}

TEST_CASE("AnyAddress default port 0 loopback") {
  AnyAddress addr(0);

  CHECK(addr.IsIPv4());
  CHECK(addr.ToIp() == "127.0.0.1");
}

TEST_CASE("AnyAddress default construction is AF_UNSPEC and inert") {
  AnyAddress addr;

  CHECK_FALSE(addr.IsIPv4());
  CHECK_FALSE(addr.IsIPv6());
  CHECK_FALSE(addr.IsValid());
  CHECK(addr.SockAddrLen() == 0);
  CHECK(addr.ToPort() == 0);
  CHECK(addr.ToIpPort() == "<invalid>");
}

TEST_CASE("AnyAddress round-trip through sockaddr_storage") {
  AnyAddress src(12345, "10.20.30.40");
  sockaddr_storage copy;
  ::memset(&copy, 0, sizeof(copy));
  ::memcpy(&copy, src.GetSockAddr(), src.SockAddrLen());

  AnyAddress dst(copy);

  CHECK(dst.IsIPv4());
  CHECK(dst.ToIp() == "10.20.30.40");
  CHECK(dst.ToIpPort() == "10.20.30.40:12345");

  AnyAddress mutated;
  mutated.SetSockAddr(copy);
  CHECK(mutated.ToIpPort() == "10.20.30.40:12345");
}
}  // namespace mgkl
