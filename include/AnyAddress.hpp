#pragma once

#include <arpa/inet.h>

#include <cstring>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/un.h>

#include <string>

namespace mgkl {

// 协议族无关的网络地址封装（IPv4/IPv6/UNIX）
// 取代仅支持 IPv4 的旧 InetAddress：以 sockaddr_storage 为存储，
// 尺寸/族信息随实体携带，调用点不再假设 sockaddr_in
class AnyAddress {
public:
    AnyAddress() {
        ::memset(&storage_, 0, sizeof(storage_));
    }

    explicit AnyAddress(uint16_t port, const std::string & ip = "127.0.0.1");

    explicit AnyAddress(const sockaddr_storage & storage):
        storage_(storage) {}

    std::string toIp() const;

    std::string toIpPort() const;

    uint16_t toPort() const;

    sa_family_t family() const {
        return static_cast<sa_family_t>(storage_.ss_family);
    }

    bool isIPv4() const {
        return family() == AF_INET;
    }

    bool isIPv6() const {
        return family() == AF_INET6;
    }

    const sockaddr * getSockAddr() const {
        return reinterpret_cast<const sockaddr *>(&storage_);
    }

    sockaddr * getSockAddrForWrite() {
        return reinterpret_cast<sockaddr *>(&storage_);
    }

    socklen_t sockAddrLen() const;

    void setSockAddr(const sockaddr_storage & storage) {
        storage_ = storage;
    }

private:
    void initIpAndPort(uint16_t port, const char * ip);

    sockaddr_storage storage_;
};

}  // namespace mgkl
