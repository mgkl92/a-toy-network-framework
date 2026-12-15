#pragma once

#include "DgramEndpoint.hpp"

#include <string>
#include <utility>

namespace mgkl {

class EventLoop;

// 无连接 UDP 客户端：构造时绑定本地地址并开始收包。
// 默认 0.0.0.0:0（IPv4）；IPv6 请显式传 AnyAddress(0, "::1") 或 "::"。
class DgramClient: public DgramEndpoint {
public:
    DgramClient(EventLoop * loop, std::string name):
        DgramEndpoint(loop, AnyAddress(0, "0.0.0.0"), std::move(name)) {
        start();
    }

    DgramClient(EventLoop * loop, const AnyAddress & localAddr, std::string name):
        DgramEndpoint(loop, localAddr, std::move(name)) {
        start();
    }
};

}  // namespace mgkl
