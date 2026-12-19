#ifndef MGKL_CODEC_CODEC_H_
#define MGKL_CODEC_CODEC_H_

#include <cstdint>
#include <functional>
#include <optional>
#include <string>

#include "mgkl/base/non_copyable.h"
#include "mgkl/base/timestamp.h"

namespace mgkl {

class Buffer;

// 协议消息：msgId 由具体协议定义；无消息类型的协议（如 HTTP）填 0
struct CodecMessage {
  uint32_t msg_id = 0;
  std::string payload;
};

enum class CodecStatus {
  kOk,
  kInvalidData,
  kMessageTooLarge,
  kUnsupported,
};

// 协议编解码抽象（muduo Decode(Buffer&) 契约）：
// - Decode 从连接读缓冲中消费完整消息，每解出一条回调一次；kOk 也涵盖
//   仅收到半包、等待更多字节的情况
// - Encode 生成待发送字节；无法编码返回 nullopt（不再用空串表示失败）
// 实现需无状态或自行保证线程安全：同一连接的消息回调固定在其 loop 线程
class Codec : NonCopyable {
 public:
  using MessageCallback = std::function<void(const CodecMessage&, Timestamp)>;

  virtual ~Codec() = default;

  virtual CodecStatus Decode(Buffer& buf, Timestamp receive_time,
                             const MessageCallback& cb) = 0;

  virtual std::optional<std::string> Encode(
      const CodecMessage& message) const = 0;
};

}  // namespace mgkl

#endif  // MGKL_CODEC_CODEC_H_
