#include "mgkl/http/http_codec.h"

#include <optional>
#include <string>
#include <utility>

#include "mgkl/base/buffer.h"

namespace mgkl {

CodecStatus HttpCodec::Decode(Buffer& buf, Timestamp receive_time,
                              const MessageCallback& cb) {
  while (buf.ReadableBytes() > 0) {
    std::string raw;
    const HttpRequestParser::Status status =
        HttpRequestParser::ParseFrame(buf, &raw);

    if (status == HttpRequestParser::Status::kNeedMore) {
      return CodecStatus::kOk;
    }

    if (status != HttpRequestParser::Status::kOk) {
      if (status == HttpRequestParser::Status::kHeadersTooLarge ||
          status == HttpRequestParser::Status::kBodyTooLarge) {
        return CodecStatus::kMessageTooLarge;
      }

      if (status == HttpRequestParser::Status::kUnsupported) {
        return CodecStatus::kUnsupported;
      }

      return CodecStatus::kInvalidData;
    }

    cb(CodecMessage{0, std::move(raw)}, receive_time);
  }

  return CodecStatus::kOk;
}

std::optional<std::string> HttpCodec::Encode(
    const CodecMessage& message) const {
  return message.payload;
}

}  // namespace mgkl
