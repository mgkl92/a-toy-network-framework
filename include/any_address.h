#ifndef MGKL_INCLUDE_ANY_ADDRESS_H_
#define MGKL_INCLUDE_ANY_ADDRESS_H_

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>

#include <cstring>
#include <string>

namespace mgkl {

// 协议族无关的网络地址封装（IPv4/IPv6）
// 取代仅支持 IPv4 的旧 InetAddress：以 sockaddr_storage 为存储，
// 尺寸/族信息随实体携带，调用点不再假设 sockaddr_in
class AnyAddress {
 public:
  AnyAddress() { ::memset(&storage_, 0, sizeof(storage_)); }

  explicit AnyAddress(uint16_t port, const std::string& ip = "127.0.0.1");

  explicit AnyAddress(const sockaddr_storage& storage)
      : storage_(storage),
        valid_(storage.ss_family == AF_INET || storage.ss_family == AF_INET6) {}

  std::string ToIp() const;

  std::string ToIpPort() const;

  uint16_t ToPort() const;

  sa_family_t Family() const {
    return static_cast<sa_family_t>(storage_.ss_family);
  }

  // false 表示 IP 解析失败并回退到 127.0.0.1（或 AF_UNSPEC 默认构造）
  bool IsValid() const { return valid_; }

  bool IsIPv4() const { return Family() == AF_INET; }

  bool IsIPv6() const { return Family() == AF_INET6; }

  const sockaddr* GetSockAddr() const {
    return reinterpret_cast<const sockaddr*>(&storage_);
  }

  sockaddr* GetSockAddrForWrite() {
    return reinterpret_cast<sockaddr*>(&storage_);
  }

  socklen_t SockAddrLen() const;

  void SetSockAddr(const sockaddr_storage& storage) {
    storage_ = storage;
    valid_ = storage.ss_family == AF_INET || storage.ss_family == AF_INET6;
  }

 private:
  void InitIpAndPort(uint16_t port, const char* ip);

  sockaddr_storage storage_;
  bool valid_ = false;
};

}  // namespace mgkl

#endif  // MGKL_INCLUDE_ANY_ADDRESS_H_
