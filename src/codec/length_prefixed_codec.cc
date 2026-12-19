#include "mgkl/codec/length_prefixed_codec.h"

#include <arpa/inet.h>

#include <cstring>
#include <optional>
#include <utility>

#include "mgkl/base/buffer.h"

namespace mgkl {

namespace {

uint32_t Load32(const char* p) {
  uint32_t value = 0;
  ::memcpy(&value, p, sizeof(value));
  return value;
}

void Store32(char* p, uint32_t value) {
  uint32_t network = ::htonl(value);
  ::memcpy(p, &network, sizeof(network));
}

}  // namespace

CodecStatus LengthPrefixedCodec::Decode(Buffer& buf, Timestamp receive_time,
                                        const MessageCallback& cb) {
  while (buf.ReadableBytes() >= kHeaderBytes) {
    const char* p = buf.Peek();
    const uint32_t magic = ::ntohl(Load32(p));
    const uint8_t version = static_cast<uint8_t>(p[4]);
    const uint32_t msg_id = ::ntohl(Load32(p + 5));
    const uint32_t length = ::ntohl(Load32(p + 9));

    if (magic != kMagic || version != kVersion) {
      return CodecStatus::kInvalidData;
    }

    if (length > kMaxPayloadBytes) {
      return CodecStatus::kMessageTooLarge;
    }

    if (buf.ReadableBytes() < kHeaderBytes + length) {
      return CodecStatus::kOk;  // 半包：等下一次读取
    }

    buf.Retrieve(kHeaderBytes);

    CodecMessage message;
    message.msg_id = msg_id;
    message.payload = buf.RetrieveAsString(length);
    cb(message, receive_time);
  }

  return CodecStatus::kOk;
}

std::optional<std::string> LengthPrefixedCodec::Encode(
    const CodecMessage& message) const {
  if (message.payload.size() > kMaxPayloadBytes) {
    return std::nullopt;
  }

  std::string frame(kHeaderBytes, '\0');
  Store32(&frame[0], kMagic);
  frame[4] = static_cast<char>(kVersion);
  Store32(&frame[5], message.msg_id);
  Store32(&frame[9], static_cast<uint32_t>(message.payload.size()));
  frame.append(message.payload);
  return std::optional<std::string>(std::move(frame));
}

}  // namespace mgkl
