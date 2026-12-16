#ifndef MGKL_INCLUDE_CODEC_H_
#define MGKL_INCLUDE_CODEC_H_

#include <cstdint>
#include <functional>
#include <string>

#include "non_copyable.h"
#include "timestamp.h"

namespace mgkl {

class Buffer;

// 协议消息：msgId 由具体协议定义；无消息类型的协议（如 HTTP）填 0
struct CodecMessage {
  uint32_t msg_id = 0;
  std::string payload;
};

// 协议编解码抽象（muduo Decode(Buffer&) 契约）：
// - Decode 从连接读缓冲中消费完整消息，每解出一条回调一次
// - Encode 生成待发送字节；协议无法编码时返回空串
// 实现需无状态或自行保证线程安全：同一连接的消息回调固定在其 loop 线程
class Codec : NonCopyable {
 public:
  using MessageCallback = std::function<void(const CodecMessage&, Timestamp)>;

  virtual ~Codec() = default;

  // 返回 false 表示协议错误（非法魔数/版本/长度），调用方应关闭连接
  virtual bool Decode(Buffer& buf, Timestamp receive_time,
                      const MessageCallback& cb) = 0;

  virtual std::string Encode(const CodecMessage& message) const = 0;
};

}  // namespace mgkl

#endif  // MGKL_INCLUDE_CODEC_H_
