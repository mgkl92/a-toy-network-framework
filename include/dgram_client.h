#ifndef MGKL_INCLUDE_DGRAM_CLIENT_H_
#define MGKL_INCLUDE_DGRAM_CLIENT_H_

#include <string>
#include <utility>

#include "dgram_endpoint.h"

namespace mgkl {

class EventLoop;

// 无连接 UDP 客户端：构造时绑定本地地址并开始收包。
// 默认 0.0.0.0:0（IPv4）；IPv6 请显式传 AnyAddress(0, "::1") 或 "::"。
class DgramClient : public DgramEndpoint {
 public:
  DgramClient(EventLoop* loop, std::string name)
      : DgramEndpoint(loop, AnyAddress(0, "0.0.0.0"), std::move(name)) {
    Start();
  }

  DgramClient(EventLoop* loop, const AnyAddress& local_addr, std::string name)
      : DgramEndpoint(loop, local_addr, std::move(name)) {
    Start();
  }
};

}  // namespace mgkl

#endif  // MGKL_INCLUDE_DGRAM_CLIENT_H_
