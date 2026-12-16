#ifndef MGKL_INCLUDE_CALLBACKS_H_
#define MGKL_INCLUDE_CALLBACKS_H_

#include <functional>
#include <memory>

namespace mgkl {

class Buffer;
class TcpConnection;
class Timestamp;

using TcpConnectionPtr = std::shared_ptr<TcpConnection>;

using ConnectionCallback = std::function<void(const TcpConnectionPtr&)>;

using CloseCallback = std::function<void(const TcpConnectionPtr&)>;

using WriteCompleteCallback = std::function<void(const TcpConnectionPtr&)>;

using HighWaterMarkCallback =
    std::function<void(const TcpConnectionPtr, size_t)>;

using MessageCallback =
    std::function<void(const TcpConnectionPtr&, Buffer*, Timestamp)>;

}  // namespace mgkl

#endif  // MGKL_INCLUDE_CALLBACKS_H_
