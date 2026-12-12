#include "AnyAddress.hpp"

#include "Logger.hpp"

#include <netdb.h>
#include <cstring>
#include <cstdio>

namespace mgkl {

AnyAddress::AnyAddress(uint16_t port, const std::string & ip) {
    ::memset(&storage_, 0, sizeof(storage_));
    initIpAndPort(port, ip.c_str());
}

void AnyAddress::initIpAndPort(uint16_t port, const char * ip) {
    // 先按 IPv4 解析（含点分十进制与 "0.0.0.0"），失败则按 IPv6 解析
    // （含 "::" 与 "::1"），再失败回退到本地回环
    struct in_addr v4;
    struct in6_addr v6;

    if (::inet_pton(AF_INET, ip, &v4) == 1) {
        struct sockaddr_in * addr = reinterpret_cast<struct sockaddr_in *>(&storage_);
        addr->sin_family = AF_INET;
        addr->sin_port = ::htons(port);
        addr->sin_addr = v4;
    } else if (::inet_pton(AF_INET6, ip, &v6) == 1) {
        struct sockaddr_in6 * addr = reinterpret_cast<struct sockaddr_in6 *>(&storage_);
        addr->sin6_family = AF_INET6;
        addr->sin6_port = ::htons(port);
        addr->sin6_addr = v6;
    } else {
        // 非法 IP：显式告警后回退到本地回环（不静默降级，也不直接终止）
        LOG_ERROR("AnyAddress: cannot parse ip '%s', falling back to 127.0.0.1", ip);
        struct sockaddr_in * addr = reinterpret_cast<struct sockaddr_in *>(&storage_);
        addr->sin_family = AF_INET;
        addr->sin_port = ::htons(port);
        addr->sin_addr.s_addr = ::htonl(INADDR_LOOPBACK);
    }
}

socklen_t AnyAddress::sockAddrLen() const {
    switch (family()) {
    case AF_INET:
        return sizeof(sockaddr_in);
    case AF_INET6:
        return sizeof(sockaddr_in6);
    default:
        // AF_UNSPEC（默认构造未初始化）：返回 0 让误用者得到明确错误，
        // 而不是一个垃圾长度
        return 0;
    }
}

std::string AnyAddress::toIp() const {
    char buf[INET6_ADDRSTRLEN] = { 0 };

    if (family() == AF_INET) {
        const struct sockaddr_in * addr = reinterpret_cast<const struct sockaddr_in *>(&storage_);
        ::inet_ntop(AF_INET, &addr->sin_addr, buf, sizeof(buf));
    } else if (family() == AF_INET6) {
        const struct sockaddr_in6 * addr = reinterpret_cast<const struct sockaddr_in6 *>(&storage_);
        ::inet_ntop(AF_INET6, &addr->sin6_addr, buf, sizeof(buf));
    }

    return buf;
}

std::string AnyAddress::toIpPort() const {
    char host[NI_MAXHOST] = { 0 };
    char service[NI_MAXSERV] = { 0 };

    int ret = ::getnameinfo(getSockAddr(), sockAddrLen(),
                            host, sizeof(host), service, sizeof(service),
                            NI_NUMERICHOST | NI_NUMERICSERV);

    if (ret != 0) {
        return "<invalid>";
    }

    // IPv6 遵循 URL 惯例加方括号：[::1]:8080
    if (family() == AF_INET6) {
        char buf[NI_MAXHOST + NI_MAXSERV + 4] = { 0 };
        ::snprintf(buf, sizeof(buf), "[%s]:%s", host, service);
        return buf;
    }

    std::string result(host);
    result += ":";
    result += service;
    return result;
}

uint16_t AnyAddress::toPort() const {
    if (family() == AF_INET) {
        return ::ntohs(reinterpret_cast<const struct sockaddr_in *>(&storage_)->sin_port);
    } else if (family() == AF_INET6) {
        return ::ntohs(reinterpret_cast<const struct sockaddr_in6 *>(&storage_)->sin6_port);
    }
    return 0;
}

}  // namespace mgkl
