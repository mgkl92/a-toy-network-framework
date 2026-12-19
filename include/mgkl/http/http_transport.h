#ifndef MGKL_HTTP_HTTP_TRANSPORT_H_
#define MGKL_HTTP_HTTP_TRANSPORT_H_

#include <functional>

#include "mgkl/base/any_address.h"
#include "mgkl/base/non_copyable.h"
#include "mgkl/base/status.h"
#include "mgkl/http/http_session.h"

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

#endif  // MGKL_HTTP_HTTP_TRANSPORT_H_
