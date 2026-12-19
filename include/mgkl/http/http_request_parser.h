#ifndef MGKL_HTTP_HTTP_REQUEST_PARSER_H_
#define MGKL_HTTP_HTTP_REQUEST_PARSER_H_

#include <cstddef>
#include <string>

#include "mgkl/base/non_copyable.h"

namespace mgkl {

class Buffer;
class HttpRequest;

// 每连接 HTTP/1.x 请求解析器：单一拥有消息边界与 Content-Length 策略。
// 当前实现无状态，但按连接持有，为后续流式/分块解析留出状态接缝。
class HttpRequestParser : NonCopyable {
 public:
  enum class Status {
    kNeedMore,
    kOk,
    kBadRequest,
    kHeadersTooLarge,
    kBodyTooLarge,
    kUnsupported,
  };

  static constexpr size_t kMaxHeaderBytes = 16 * 1024;
  static constexpr size_t kMaxBodyBytes = 4 * 1024 * 1024;

  Status Parse(Buffer& buf, HttpRequest* request);

  // 仅切出完整原始请求帧（HttpCodec 等 Codec 适配器复用同一边界策略）
  static Status ParseFrame(Buffer& buf, std::string* raw);
};

}  // namespace mgkl

#endif  // MGKL_HTTP_HTTP_REQUEST_PARSER_H_
