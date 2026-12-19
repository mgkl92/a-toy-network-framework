#ifndef MGKL_HTTP_HTTP_CODEC_H_
#define MGKL_HTTP_HTTP_CODEC_H_

#include <cstddef>
#include <optional>
#include <string>

#include "mgkl/codec/codec.h"
#include "mgkl/http/http_request_parser.h"

namespace mgkl {

// HTTP/1.x 字节帧适配器：把完整请求切为 CodecMessage，供通用 Codec 路径使用；
// 边界策略与 HttpRequestParser 共享，HttpServer 直接使用解析器避免双重解析。
class HttpCodec : public Codec {
 public:
  static constexpr size_t kMaxHeaderBytes = HttpRequestParser::kMaxHeaderBytes;
  static constexpr size_t kMaxBodyBytes = HttpRequestParser::kMaxBodyBytes;

  CodecStatus Decode(Buffer& buf, Timestamp receive_time,
                     const MessageCallback& cb) override;

  std::optional<std::string> Encode(const CodecMessage& message) const override;
};

}  // namespace mgkl

#endif  // MGKL_HTTP_HTTP_CODEC_H_
