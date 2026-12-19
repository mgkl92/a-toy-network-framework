#ifndef MGKL_CODEC_LENGTH_PREFIXED_CODEC_H_
#define MGKL_CODEC_LENGTH_PREFIXED_CODEC_H_

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

#include "mgkl/codec/codec.h"

namespace mgkl {

// 长度前缀帧（大端）：
//
//   | magic:4 | version:1 | msgId:4 | length:4 | payload:length |
//   |  "MGKL" |    0x01   |         |          |                |
//
// magic = 0x4D474B4C ("MGKL")，header 共 13 字节。
// length 只计 payload；超过 kMaxPayloadBytes
// 视为协议错误，避免恶意长度撑爆内存。
class LengthPrefixedCodec : public Codec {
 public:
  static constexpr uint32_t kMagic = 0x4D474B4C;
  static constexpr uint8_t kVersion = 1;
  static constexpr size_t kHeaderBytes = 13;
  static constexpr uint32_t kMaxPayloadBytes = 16u * 1024 * 1024;

  CodecStatus Decode(Buffer& buf, Timestamp receive_time,
                     const MessageCallback& cb) override;

  std::optional<std::string> Encode(const CodecMessage& message) const override;
};

}  // namespace mgkl

#endif  // MGKL_CODEC_LENGTH_PREFIXED_CODEC_H_
