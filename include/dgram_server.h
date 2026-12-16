#ifndef MGKL_INCLUDE_DGRAM_SERVER_H_
#define MGKL_INCLUDE_DGRAM_SERVER_H_

#include <string>
#include <utility>

#include "dgram_endpoint.h"

namespace mgkl {

class EventLoop;

// 无连接 UDP 服务端：构造时 bind，继承的 start() 开始收包。
// 每条报文携带来源地址，回调可用 SendTo(peer, ...) 回复。
class DgramServer : public DgramEndpoint {
 public:
  DgramServer(EventLoop* loop, const AnyAddress& bind_addr, std::string name)
      : DgramEndpoint(loop, bind_addr, std::move(name)) {}
};

}  // namespace mgkl

#endif  // MGKL_INCLUDE_DGRAM_SERVER_H_
