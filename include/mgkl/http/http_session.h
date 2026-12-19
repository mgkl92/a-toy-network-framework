#ifndef MGKL_HTTP_HTTP_SESSION_H_
#define MGKL_HTTP_HTTP_SESSION_H_

#include <functional>
#include <memory>
#include <string>

#include "mgkl/base/non_copyable.h"

namespace mgkl {

class Buffer;
class EventLoop;
class Timestamp;

// 传输层抽象给 HTTP 层的单连接会话句柄：明文与 TLS 适配器各自实现，
// HTTP 层只面对这个接口，不接触 TcpConnection / SSL 内部状态。
class HttpSession : NonCopyable {
 public:
  using MessageCallback = std::function<void(Buffer&, Timestamp)>;
  using CloseCallback = std::function<void()>;

  virtual ~HttpSession() = default;

  virtual EventLoop* GetLoop() const = 0;

  virtual const std::string& Name() const = 0;

  virtual void SetMessageCallback(const MessageCallback& cb) = 0;

  virtual void SetCloseCallback(const CloseCallback& cb) = 0;

  virtual bool Send(const std::string& data) = 0;

  virtual void Shutdown() = 0;

  virtual void ForceClose() = 0;
};

using HttpSessionPtr = std::shared_ptr<HttpSession>;

}  // namespace mgkl

#endif  // MGKL_HTTP_HTTP_SESSION_H_
