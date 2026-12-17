#ifndef MGKL_INCLUDE_HTTP_TRANSPORT_H_
#define MGKL_INCLUDE_HTTP_TRANSPORT_H_

#include <functional>

#include "any_address.h"
#include "http_session.h"
#include "non_copyable.h"
#include "status.h"

namespace mgkl {

// HTTP 传输抽象：负责监听、为每个连接创建 HttpSession，并通知上层。
class HttpTransport : NonCopyable {
 public:
  using SessionCallback = std::function<void(const HttpSessionPtr&)>;

  virtual ~HttpTransport() = default;

  virtual void SetSessionCallback(const SessionCallback& cb) = 0;

  virtual void SetThreadNum(int num_threads) = 0;

  virtual Status Start() = 0;

  virtual AnyAddress ListenAddress() const = 0;
};

}  // namespace mgkl

#endif  // MGKL_INCLUDE_HTTP_TRANSPORT_H_
