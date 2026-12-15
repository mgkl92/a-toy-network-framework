#pragma once

#include "Codec.hpp"

#include <cstddef>
#include <string>

namespace mgkl {

// HTTP/1.x 消息边界编解码：只负责从字节流中切出完整请求/响应。
// decode 产出 CodecMessage{0, rawRequest}，由 HttpServer 解析；
// encode 原样返回 payload（payload 应是完整响应字节）。
// 无成员状态，可被多连接共享；仅支持 Content-Length，不支持 chunked。
class HttpCodec: public Codec {
public:
    static constexpr size_t kMaxHeaderBytes = 16 * 1024;
    static constexpr size_t kMaxBodyBytes = 4 * 1024 * 1024;

    bool decode(Buffer & buf, Timestamp receiveTime, const MessageCallback & cb) override;

    std::string encode(const CodecMessage & message) const override;
};

}  // namespace mgkl
