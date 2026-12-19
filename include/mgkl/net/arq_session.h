#ifndef MGKL_NET_ARQ_SESSION_H_
#define MGKL_NET_ARQ_SESSION_H_

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "mgkl/base/any_address.h"
#include "mgkl/base/non_copyable.h"

namespace mgkl {

class DgramEndpoint;
class EventLoop;
class Timestamp;

// 简化可靠 UDP（ARQ）：单 peer 会话，消息按 MTU 分段
// - 滑动窗口 + 累积 ACK + 32 位 SACK 位图
// - RTO 指数退避重传；SACK 显示 3 个后续包到达时快速重传（每个 hole 一次）
// - 接收端按 seq 有序交付并在消息级重组；发送端按消息顺序连续发送分片，
//   因此同一时刻只保留一条未完成重组。违反此假设的分片计入
//   invalid_fragments 并丢弃。
// 不做拥塞控制 / FEC / 流模式，也不与 KCP 线缆兼容。
// 线程契约：构造/析构/connect/send 均在所属 EventLoop 线程；回调同线程。
// 生命周期：消息回调中不得直接析构本对象（如需销毁，排队到下一轮 loop）。
// seq/msgId 按 uint32 递增，不处理回绕（toy 规模）。
class ArqSession : NonCopyable {
 public:
  using MessageCallback = std::function<void(const std::string& message)>;

  struct Stats {
    uint64_t packets_sent = 0;
    uint64_t packets_received = 0;
    uint64_t packets_retransmitted = 0;
    uint64_t fast_retransmits = 0;
    uint64_t rto_fires = 0;
    uint64_t messages_sent = 0;
    uint64_t messages_received = 0;
    uint64_t ack_packets_sent = 0;
    uint64_t invalid_fragments = 0;
    uint64_t messages_dropped = 0;
  };

  ArqSession(EventLoop* loop, const AnyAddress& local_addr, std::string name);

  ~ArqSession();

  // 客户端设置目的地址；服务端可省略，首个合法报文会学习 peer
  void Connect(const AnyAddress& peer);

  // 发送一条消息（自动分段）；peer 未知/过大/队列已满时返回 false
  bool Send(const std::string& message);

  void SetMessageCallback(const MessageCallback& cb) { message_callback_ = cb; }

  const AnyAddress& LocalAddress() const;

  Stats stats() const { return stats_; }

 private:
  struct Packet {
    uint32_t seq = 0;
    uint32_t msg_id = 0;
    uint16_t frag_index = 0;
    uint16_t frag_count = 0;
    std::string payload;
  };

  struct Reassembly {
    uint32_t msg_id = 0;
    uint16_t frag_count = 0;
    std::vector<std::string> fragments;
  };

  void HandleDatagram(const AnyAddress& from, const char* data, size_t len,
                      Timestamp receive_time);
  void ProcessAck(uint32_t ack, uint32_t sack);
  void ProcessData(const Packet& packet);
  void DeliverFragment(const Packet& packet);
  void SendAck();
  void SendPacket(const Packet& packet, uint8_t flags);
  void PumpSend();
  void ArmRto();
  void EnsureRto();
  void OnRto();
  void RetransmitOldest(bool fast);
  uint32_t SackBitmap() const;

  EventLoop* loop_;
  const std::string name_;
  std::unique_ptr<DgramEndpoint> endpoint_;

  MessageCallback message_callback_;
  AnyAddress peer_;
  bool peer_set_;

  // 发送侧
  uint32_t next_seq_;
  uint32_t last_ack_;
  uint32_t fast_retransmit_seq_;
  uint32_t next_msg_id_;
  int rto_ms_;
  uint64_t rto_timer_id_;
  std::deque<Packet> send_queue_;
  std::map<uint32_t, Packet> in_flight_;

  // 接收侧
  uint32_t expected_seq_;
  std::map<uint32_t, Packet> recv_buffer_;
  bool reassembly_active_ = false;
  Reassembly reassembly_;

  Stats stats_;
};

}  // namespace mgkl

#endif  // MGKL_NET_ARQ_SESSION_H_
