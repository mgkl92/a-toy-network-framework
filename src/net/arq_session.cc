#include "mgkl/net/arq_session.h"

#include <arpa/inet.h>

#include <algorithm>
#include <cstring>
#include <utility>

#include "mgkl/base/timestamp.h"
#include "mgkl/log/logger.h"
#include "mgkl/net/dgram_endpoint.h"
#include "mgkl/reactor/event_loop.h"

namespace mgkl {

namespace {

constexpr uint16_t kMagic = 0x4152;  // "AR"
constexpr uint8_t kVersion = 1;
constexpr size_t kHeaderBytes = 24;
constexpr size_t kMaxPayload = 1200;  // MTU segmentation unit
constexpr uint32_t kWindow = 32;
constexpr int kBaseRtoMs = 200;
constexpr int kMaxRtoMs = 2000;
constexpr size_t kMaxMessageBytes = 8 * 1024 * 1024;
constexpr size_t kMaxFragments =
    (kMaxMessageBytes + kMaxPayload - 1) / kMaxPayload;
constexpr size_t kMaxQueuedPackets = 8192;
constexpr uint8_t kFlagData = 0x01;
constexpr uint8_t kFlagAck = 0x02;

uint16_t Load16(const char* p) {
  uint16_t value = 0;
  ::memcpy(&value, p, sizeof(value));
  return value;
}

uint32_t Load32(const char* p) {
  uint32_t value = 0;
  ::memcpy(&value, p, sizeof(value));
  return value;
}

void Store16(char* p, uint16_t value) {
  uint16_t network = ::htons(value);
  ::memcpy(p, &network, sizeof(network));
}

void Store32(char* p, uint32_t value) {
  uint32_t network = ::htonl(value);
  ::memcpy(p, &network, sizeof(network));
}

}  // namespace

ArqSession::ArqSession(EventLoop* loop, const AnyAddress& local_addr,
                       std::string name)
    : loop_(loop),
      name_(std::move(name)),
      peer_set_(false),
      next_seq_(1),
      last_ack_(0),
      fast_retransmit_seq_(0),
      next_msg_id_(1),
      rto_ms_(kBaseRtoMs),
      rto_timer_id_(0),
      expected_seq_(1) {
  loop_->AssertInLoopThread();

  endpoint_.reset(new DgramEndpoint(loop_, local_addr, name_ + "#dgram"));
  endpoint_->SetMessageCallback([this](const AnyAddress& from, const char* data,
                                       size_t len, Timestamp receive_time) {
    HandleDatagram(from, data, len, receive_time);
  });
  endpoint_->Start();
}

ArqSession::~ArqSession() {
  loop_->AssertInLoopThread();

  if (rto_timer_id_ != 0) {
    loop_->Cancel(rto_timer_id_);
  }

  endpoint_.reset();
}

void ArqSession::Connect(const AnyAddress& peer) {
  loop_->AssertInLoopThread();
  peer_ = peer;
  peer_set_ = true;
}

const AnyAddress& ArqSession::LocalAddress() const {
  return endpoint_->LocalAddress();
}

bool ArqSession::Send(const std::string& message) {
  loop_->AssertInLoopThread();

  if (!peer_set_) {
    LOG_ERROR("ArqSession[%s]: send before peer is known", name_.c_str());
    ++stats_.messages_dropped;
    return false;
  }

  if (message.size() > kMaxMessageBytes) {
    LOG_ERROR("ArqSession[%s]: message too large (%zu bytes)", name_.c_str(),
              message.size());
    ++stats_.messages_dropped;
    return false;
  }

  const size_t frag_count =
      message.empty() ? 1 : (message.size() + kMaxPayload - 1) / kMaxPayload;

  if (frag_count > kMaxFragments) {
    LOG_ERROR("ArqSession[%s]: too many fragments (%zu)", name_.c_str(),
              frag_count);
    ++stats_.messages_dropped;
    return false;
  }

  if (send_queue_.size() + in_flight_.size() + frag_count > kMaxQueuedPackets) {
    LOG_ERROR("ArqSession[%s]: send queue full (%zu packets)", name_.c_str(),
              kMaxQueuedPackets);
    ++stats_.messages_dropped;
    return false;
  }

  const uint32_t msg_id = next_msg_id_++;

  for (size_t i = 0; i < frag_count; ++i) {
    Packet packet;
    packet.seq = next_seq_++;
    packet.msg_id = msg_id;
    packet.frag_index = static_cast<uint16_t>(i);
    packet.frag_count = static_cast<uint16_t>(frag_count);
    packet.payload = message.substr(i * kMaxPayload, kMaxPayload);
    send_queue_.push_back(std::move(packet));
  }

  ++stats_.messages_sent;
  PumpSend();
  EnsureRto();
  return true;
}

void ArqSession::HandleDatagram(const AnyAddress& from, const char* data,
                                size_t len, Timestamp) {
  if (len < kHeaderBytes) {
    return;
  }

  const char* p = data;
  const uint16_t magic = ::ntohs(Load16(p));
  const uint8_t version = static_cast<uint8_t>(p[2]);
  const uint8_t flags = static_cast<uint8_t>(p[3]);

  if (magic != kMagic || version != kVersion) {
    return;
  }

  if ((flags & (kFlagData | kFlagAck)) == 0 ||
      (flags & ~(kFlagData | kFlagAck)) != 0) {
    return;
  }

  const uint32_t seq = ::ntohl(Load32(p + 4));
  const uint32_t ack = ::ntohl(Load32(p + 8));
  const uint32_t sack = ::ntohl(Load32(p + 12));
  const uint32_t msg_id = ::ntohl(Load32(p + 16));
  const uint16_t frag_index = ::ntohs(Load16(p + 20));
  const uint16_t frag_count = ::ntohs(Load16(p + 22));
  const size_t payload_len = len - kHeaderBytes;

  if (flags & kFlagData) {
    if (payload_len > kMaxPayload || frag_count == 0 ||
        frag_index >= frag_count || frag_count > kMaxFragments) {
      return;
    }
  }

  if (!peer_set_) {
    // 只允许 DATA 报文学习 peer：伪造 ACK 不能抢占单 peer 会话
    if (!(flags & kFlagData)) {
      return;
    }

    peer_ = from;
    peer_set_ = true;
  } else if (from.ToIpPort() != peer_.ToIpPort()) {
    return;  // 单 peer 会话：丢弃其它来源
  }

  ProcessAck(ack, sack);

  if (flags & kFlagData) {
    Packet packet;
    packet.seq = seq;
    packet.msg_id = msg_id;
    packet.frag_index = frag_index;
    packet.frag_count = frag_count;
    packet.payload.assign(data + kHeaderBytes, payload_len);
    ++stats_.packets_received;
    ProcessData(packet);
  }
}

void ArqSession::ProcessAck(uint32_t ack, uint32_t sack) {
  if (ack == 0 || ack > next_seq_) {
    return;
  }

  bool new_cumulative = false;

  if (ack > last_ack_) {
    last_ack_ = ack;
    fast_retransmit_seq_ = 0;
    rto_ms_ = kBaseRtoMs;
    new_cumulative = true;
  }

  while (!in_flight_.empty() && in_flight_.begin()->first < ack) {
    in_flight_.erase(in_flight_.begin());
  }

  uint32_t sack_count = 0;

  for (uint32_t i = 0; i < 32; ++i) {
    if (sack & (1u << i)) {
      ++sack_count;
      in_flight_.erase(ack + 1 + i);
    }
  }

  // SACK 显示至少 3 个后续包已到达，而累积 ACK 仍停在 hole：
  // 每个 hole 只快重传一次，避免重传本身产生的重复 ACK 形成风暴
  if (sack_count >= 3 && !in_flight_.empty() &&
      fast_retransmit_seq_ != in_flight_.begin()->first) {
    fast_retransmit_seq_ = in_flight_.begin()->first;
    RetransmitOldest(true);
  }

  PumpSend();

  // RTO 锚定最老未确认包：只有累积 ACK 前移才重置计时器；
  // 持续重复 ACK / SACK 进展 / 新 send 不得把超时无限推后
  if (new_cumulative) {
    ArmRto();
  } else {
    EnsureRto();
  }
}

void ArqSession::ProcessData(const Packet& packet) {
  if (packet.seq == 0) {
    return;
  }

  if (packet.seq < expected_seq_) {
    SendAck();  // 重复包：重申累积 ACK
    return;
  }

  if (packet.seq - expected_seq_ >= kWindow) {
    SendAck();  // 窗口外：丢弃
    return;
  }

  if (recv_buffer_.find(packet.seq) == recv_buffer_.end()) {
    recv_buffer_.emplace(packet.seq, packet);
  }

  for (;;) {
    auto it = recv_buffer_.find(expected_seq_);

    if (it == recv_buffer_.end()) {
      break;
    }

    Packet ready = std::move(it->second);
    recv_buffer_.erase(it);
    ++expected_seq_;
    DeliverFragment(ready);
  }

  SendAck();
}

void ArqSession::DeliverFragment(const Packet& packet) {
  if (packet.frag_count > kMaxFragments) {
    ++stats_.invalid_fragments;
    return;
  }

  if (packet.frag_count <= 1) {
    if (reassembly_active_) {
      ++stats_.invalid_fragments;
      return;
    }

    ++stats_.messages_received;

    if (message_callback_) {
      message_callback_(packet.payload);
    }

    return;
  }

  if (!reassembly_active_) {
    if (packet.frag_index != 0) {
      ++stats_.invalid_fragments;
      return;
    }

    reassembly_active_ = true;
    reassembly_.msg_id = packet.msg_id;
    reassembly_.frag_count = packet.frag_count;
    reassembly_.fragments.clear();
    reassembly_.fragments.reserve(packet.frag_count);
  } else if (reassembly_.msg_id != packet.msg_id ||
             reassembly_.frag_count != packet.frag_count ||
             packet.frag_index != reassembly_.fragments.size()) {
    // 发送端必须按消息顺序连续发送分片；交错/乱序分片属于协议违规
    ++stats_.invalid_fragments;
    return;
  }

  reassembly_.fragments.push_back(packet.payload);

  if (reassembly_.fragments.size() == reassembly_.frag_count) {
    std::string message;

    for (const std::string& fragment : reassembly_.fragments) {
      message += fragment;
    }

    reassembly_active_ = false;
    reassembly_.msg_id = 0;
    reassembly_.frag_count = 0;
    reassembly_.fragments.clear();
    ++stats_.messages_received;

    if (message_callback_) {
      message_callback_(message);
    }
  }
}

void ArqSession::SendAck() {
  Packet ack;
  ++stats_.ack_packets_sent;
  SendPacket(ack, kFlagAck);
}

void ArqSession::SendPacket(const Packet& packet, uint8_t flags) {
  if (!peer_set_) {
    return;
  }

  std::string frame(kHeaderBytes, '\0');
  Store16(&frame[0], kMagic);
  frame[2] = static_cast<char>(kVersion);
  frame[3] = static_cast<char>(flags);
  Store32(&frame[4], packet.seq);
  Store32(&frame[8], expected_seq_);
  Store32(&frame[12], SackBitmap());
  Store32(&frame[16], packet.msg_id);
  Store16(&frame[20], packet.frag_index);
  Store16(&frame[22], packet.frag_count);
  frame.append(packet.payload);
  endpoint_->SendTo(peer_, frame);
}

uint32_t ArqSession::SackBitmap() const {
  uint32_t bitmap = 0;

  for (uint32_t i = 0; i < 32; ++i) {
    if (recv_buffer_.find(expected_seq_ + 1 + i) != recv_buffer_.end()) {
      bitmap |= (1u << i);
    }
  }

  return bitmap;
}

void ArqSession::PumpSend() {
  // 发送窗口按序号空间计算：SACK 只能提前确认后续包，不能扩大接收窗口。
  // lastAck_==0 表示尚未收到 ACK，接收端 expected 从 1 开始。
  const uint32_t window_end =
      last_ack_ == 0 ? kWindow : last_ack_ + kWindow - 1;

  while (!send_queue_.empty() && in_flight_.size() < kWindow) {
    if (send_queue_.front().seq > window_end) {
      break;  // 等累积 ACK 前移
    }

    Packet packet = std::move(send_queue_.front());
    send_queue_.pop_front();
    SendPacket(packet, kFlagData);
    ++stats_.packets_sent;
    in_flight_.emplace(packet.seq, std::move(packet));
  }
}

void ArqSession::ArmRto() {
  if (rto_timer_id_ != 0) {
    loop_->Cancel(rto_timer_id_);
    rto_timer_id_ = 0;
  }

  if (in_flight_.empty()) {
    return;
  }

  rto_timer_id_ = loop_->RunAfter(static_cast<double>(rto_ms_) / 1000.0,
                                  [this]() { OnRto(); });
}

void ArqSession::EnsureRto() {
  if (rto_timer_id_ == 0 && !in_flight_.empty()) {
    ArmRto();
  }
}

void ArqSession::OnRto() {
  rto_timer_id_ = 0;

  if (in_flight_.empty()) {
    return;
  }

  ++stats_.rto_fires;
  RetransmitOldest(false);
  rto_ms_ = std::min(rto_ms_ * 2, kMaxRtoMs);
  ArmRto();
}

void ArqSession::RetransmitOldest(bool fast) {
  if (in_flight_.empty()) {
    return;
  }

  const Packet& packet = in_flight_.begin()->second;
  SendPacket(packet, kFlagData);
  ++stats_.packets_retransmitted;

  if (fast) {
    ++stats_.fast_retransmits;
  }
}

}  // namespace mgkl
