#ifndef MGKL_INCLUDE_HTTP_CODEC_H_
#define MGKL_INCLUDE_HTTP_CODEC_H_

#include <cstddef>
#include <string>

#include "codec.h"

namespace mgkl {

// HTTP/1.x 消息边界编解码：只负责从字节流中切出完整请求/响应。
// Decode 产出 CodecMessage{0, rawRequest}，由 HttpServer 解析；
// Encode 原样返回 payload（payload 应是完整响应字节）。
// 无成员状态，可被多连接共享；仅支持 Content-Length，不支持 chunked。
class HttpCodec : public Codec {
 public:
  static constexpr size_t kMaxHeaderBytes = 16 * 1024;
  static constexpr size_t kMaxBodyBytes = 4 * 1024 * 1024;

  bool Decode(Buffer& buf, Timestamp receive_time,
              const MessageCallback& cb) override;

  std::string Encode(const CodecMessage& message) const override;
};

}  // namespace mgkl

#endif  // MGKL_INCLUDE_HTTP_CODEC_H_
