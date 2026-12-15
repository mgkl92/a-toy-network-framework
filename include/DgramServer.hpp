#pragma once

#include "DgramEndpoint.hpp"

#include <string>
#include <utility>

namespace mgkl {

class EventLoop;

// 无连接 UDP 服务端：构造时 bind，继承的 start() 开始收包。
// 每条报文携带来源地址，回调可用 sendTo(peer, ...) 回复。
class DgramServer: public DgramEndpoint {
public:
    DgramServer(EventLoop * loop, const AnyAddress & bindAddr, std::string name):
        DgramEndpoint(loop, bindAddr, std::move(name)) {}
};

}  // namespace mgkl
