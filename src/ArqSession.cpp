#include "ArqSession.hpp"
#include "DgramEndpoint.hpp"
#include "EventLoop.hpp"
#include "Logger.hpp"
#include "Timestamp.hpp"

#include <arpa/inet.h>

#include <algorithm>
#include <cstring>
#include <utility>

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
constexpr size_t kMaxFragments = (kMaxMessageBytes + kMaxPayload - 1) / kMaxPayload;
constexpr size_t kMaxPendingMessages = 64;
constexpr uint8_t kFlagData = 0x01;
constexpr uint8_t kFlagAck = 0x02;

uint16_t load16(const char * p) {
    uint16_t value = 0;
    ::memcpy(&value, p, sizeof(value));
    return value;
}

uint32_t load32(const char * p) {
    uint32_t value = 0;
    ::memcpy(&value, p, sizeof(value));
    return value;
}

void store16(char * p, uint16_t value) {
    uint16_t network = ::htons(value);
    ::memcpy(p, &network, sizeof(network));
}

void store32(char * p, uint32_t value) {
    uint32_t network = ::htonl(value);
    ::memcpy(p, &network, sizeof(network));
}

}  // namespace

ArqSession::ArqSession(EventLoop * loop, const AnyAddress & localAddr, std::string name):
    loop_(loop),
    name_(std::move(name)),
    peerSet_(false),
    nextSeq_(1),
    lastAck_(0),
    fastRetransmitSeq_(0),
    nextMsgId_(1),
    rtoMs_(kBaseRtoMs),
    rtoTimerId_(0),
    expectedSeq_(1) {
    loop_->assertInLoopThread();

    endpoint_.reset(new DgramEndpoint(loop_, localAddr, name_ + "#dgram"));
    endpoint_->setMessageCallback([this](const AnyAddress & from, const char * data, size_t len,
                                         Timestamp receiveTime) {
        handleDatagram(from, data, len, receiveTime);
    });
    endpoint_->start();
}

ArqSession::~ArqSession() {
    loop_->assertInLoopThread();

    if (rtoTimerId_ != 0) {
        loop_->cancel(rtoTimerId_);
    }

    endpoint_.reset();
}

void ArqSession::connect(const AnyAddress & peer) {
    loop_->assertInLoopThread();
    peer_ = peer;
    peerSet_ = true;
}

const AnyAddress & ArqSession::localAddress() const {
    return endpoint_->localAddress();
}

void ArqSession::send(const std::string & message) {
    loop_->assertInLoopThread();

    if (!peerSet_) {
        LOG_ERROR("ArqSession[%s]: send before peer is known", name_.c_str());
        return;
    }

    if (message.size() > kMaxMessageBytes) {
        LOG_ERROR("ArqSession[%s]: message too large (%zu bytes)", name_.c_str(), message.size());
        return;
    }

    const size_t fragCount = message.empty() ? 1 : (message.size() + kMaxPayload - 1) / kMaxPayload;

    if (fragCount > kMaxFragments) {
        LOG_ERROR("ArqSession[%s]: too many fragments (%zu)", name_.c_str(), fragCount);
        return;
    }

    const uint32_t msgId = nextMsgId_++;

    for (size_t i = 0; i < fragCount; ++i) {
        Packet packet;
        packet.seq = nextSeq_++;
        packet.msgId = msgId;
        packet.fragIndex = static_cast<uint16_t>(i);
        packet.fragCount = static_cast<uint16_t>(fragCount);
        packet.payload = message.substr(i * kMaxPayload, kMaxPayload);
        sendQueue_.push_back(std::move(packet));
    }

    ++stats_.messagesSent;
    pumpSend();
    ensureRto();
}

void ArqSession::handleDatagram(const AnyAddress & from, const char * data, size_t len, Timestamp) {
    if (len < kHeaderBytes) {
        return;
    }

    const char * p = data;
    const uint16_t magic = ::ntohs(load16(p));
    const uint8_t version = static_cast<uint8_t>(p[2]);
    const uint8_t flags = static_cast<uint8_t>(p[3]);

    if (magic != kMagic || version != kVersion) {
        return;
    }

    if ((flags & (kFlagData | kFlagAck)) == 0 || (flags & ~(kFlagData | kFlagAck)) != 0) {
        return;
    }

    const uint32_t seq = ::ntohl(load32(p + 4));
    const uint32_t ack = ::ntohl(load32(p + 8));
    const uint32_t sack = ::ntohl(load32(p + 12));
    const uint32_t msgId = ::ntohl(load32(p + 16));
    const uint16_t fragIndex = ::ntohs(load16(p + 20));
    const uint16_t fragCount = ::ntohs(load16(p + 22));
    const size_t payloadLen = len - kHeaderBytes;

    if (flags & kFlagData) {
        if (payloadLen > kMaxPayload || fragCount == 0 || fragIndex >= fragCount ||
            fragCount > kMaxFragments) {
            return;
        }
    }

    if (!peerSet_) {
        // 只允许 DATA 报文学习 peer：伪造 ACK 不能抢占单 peer 会话
        if (!(flags & kFlagData)) {
            return;
        }

        peer_ = from;
        peerSet_ = true;
    } else if (from.toIpPort() != peer_.toIpPort()) {
        return;  // 单 peer 会话：丢弃其它来源
    }

    processAck(ack, sack);

    if (flags & kFlagData) {
        Packet packet;
        packet.seq = seq;
        packet.msgId = msgId;
        packet.fragIndex = fragIndex;
        packet.fragCount = fragCount;
        packet.payload.assign(data + kHeaderBytes, payloadLen);
        ++stats_.packetsReceived;
        processData(packet);
    }
}

void ArqSession::processAck(uint32_t ack, uint32_t sack) {
    if (ack == 0 || ack > nextSeq_) {
        return;
    }

    bool newCumulative = false;

    if (ack > lastAck_) {
        lastAck_ = ack;
        fastRetransmitSeq_ = 0;
        rtoMs_ = kBaseRtoMs;
        newCumulative = true;
    }

    while (!inFlight_.empty() && inFlight_.begin()->first < ack) {
        inFlight_.erase(inFlight_.begin());
    }

    uint32_t sackCount = 0;

    for (uint32_t i = 0; i < 32; ++i) {
        if (sack & (1u << i)) {
            ++sackCount;
            inFlight_.erase(ack + 1 + i);
        }
    }

    // SACK 显示至少 3 个后续包已到达，而累积 ACK 仍停在 hole：
    // 每个 hole 只快重传一次，避免重传本身产生的重复 ACK 形成风暴
    if (sackCount >= 3 && !inFlight_.empty() &&
        fastRetransmitSeq_ != inFlight_.begin()->first) {
        fastRetransmitSeq_ = inFlight_.begin()->first;
        retransmitOldest(true);
    }

    pumpSend();

    // RTO 锚定最老未确认包：只有累积 ACK 前移才重置计时器；
    // 持续重复 ACK / SACK 进展 / 新 send 不得把超时无限推后
    if (newCumulative) {
        armRto();
    } else {
        ensureRto();
    }
}

void ArqSession::processData(const Packet & packet) {
    if (packet.seq == 0) {
        return;
    }

    if (packet.seq < expectedSeq_) {
        sendAck();  // 重复包：重申累积 ACK
        return;
    }

    if (packet.seq - expectedSeq_ >= kWindow) {
        sendAck();  // 窗口外：丢弃
        return;
    }

    if (recvBuffer_.find(packet.seq) == recvBuffer_.end()) {
        recvBuffer_.emplace(packet.seq, packet);
    }

    for (;;) {
        auto it = recvBuffer_.find(expectedSeq_);

        if (it == recvBuffer_.end()) {
            break;
        }

        Packet ready = std::move(it->second);
        recvBuffer_.erase(it);
        ++expectedSeq_;
        deliverFragment(ready);
    }

    sendAck();
}

void ArqSession::deliverFragment(const Packet & packet) {
    if (packet.fragCount <= 1) {
        ++stats_.messagesReceived;

        if (messageCallback_) {
            messageCallback_(packet.payload);
        }

        return;
    }

    if (packet.fragCount > kMaxFragments) {
        return;
    }

    auto existing = reassembly_.find(packet.msgId);

    if (existing == reassembly_.end()) {
        // 上限防止伪造 msgId 的多条半成品消息无限占内存
        if (reassembly_.size() >= kMaxPendingMessages) {
            return;
        }

        existing = reassembly_.emplace(packet.msgId, Reassembly {}).first;
    }

    Reassembly & state = existing->second;

    if (state.fragments.empty()) {
        state.fragCount = packet.fragCount;
        state.fragments.resize(packet.fragCount);
        state.received.assign(packet.fragCount, 0);
    }

    if (state.fragCount != packet.fragCount || packet.fragIndex >= state.fragCount) {
        return;
    }

    if (state.received[packet.fragIndex]) {
        return;
    }

    state.received[packet.fragIndex] = 1;
    state.fragments[packet.fragIndex] = packet.payload;
    ++state.receivedCount;

    if (state.receivedCount == state.fragCount) {
        std::string message;

        for (const std::string & fragment : state.fragments) {
            message += fragment;
        }

        reassembly_.erase(packet.msgId);
        ++stats_.messagesReceived;

        if (messageCallback_) {
            messageCallback_(message);
        }
    }
}

void ArqSession::sendAck() {
    Packet ack;
    ++stats_.ackPacketsSent;
    sendPacket(ack, kFlagAck);
}

void ArqSession::sendPacket(const Packet & packet, uint8_t flags) {
    if (!peerSet_) {
        return;
    }

    std::string frame(kHeaderBytes, '\0');
    store16(&frame[0], kMagic);
    frame[2] = static_cast<char>(kVersion);
    frame[3] = static_cast<char>(flags);
    store32(&frame[4], packet.seq);
    store32(&frame[8], expectedSeq_);
    store32(&frame[12], sackBitmap());
    store32(&frame[16], packet.msgId);
    store16(&frame[20], packet.fragIndex);
    store16(&frame[22], packet.fragCount);
    frame.append(packet.payload);
    endpoint_->sendTo(peer_, frame);
}

uint32_t ArqSession::sackBitmap() const {
    uint32_t bitmap = 0;

    for (uint32_t i = 0; i < 32; ++i) {
        if (recvBuffer_.find(expectedSeq_ + 1 + i) != recvBuffer_.end()) {
            bitmap |= (1u << i);
        }
    }

    return bitmap;
}

void ArqSession::pumpSend() {
    // 发送窗口按序号空间计算：SACK 只能提前确认后续包，不能扩大接收窗口。
    // lastAck_==0 表示尚未收到 ACK，接收端 expected 从 1 开始。
    const uint32_t windowEnd = lastAck_ == 0 ? kWindow : lastAck_ + kWindow - 1;

    while (!sendQueue_.empty() && inFlight_.size() < kWindow) {
        if (sendQueue_.front().seq > windowEnd) {
            break;  // 等累积 ACK 前移
        }

        Packet packet = std::move(sendQueue_.front());
        sendQueue_.pop_front();
        sendPacket(packet, kFlagData);
        ++stats_.packetsSent;
        inFlight_.emplace(packet.seq, std::move(packet));
    }
}

void ArqSession::armRto() {
    if (rtoTimerId_ != 0) {
        loop_->cancel(rtoTimerId_);
        rtoTimerId_ = 0;
    }

    if (inFlight_.empty()) {
        return;
    }

    rtoTimerId_ = loop_->runAfter(static_cast<double>(rtoMs_) / 1000.0, [this]() {
        onRto();
    });
}

void ArqSession::ensureRto() {
    if (rtoTimerId_ == 0 && !inFlight_.empty()) {
        armRto();
    }
}

void ArqSession::onRto() {
    rtoTimerId_ = 0;

    if (inFlight_.empty()) {
        return;
    }

    ++stats_.rtoFires;
    retransmitOldest(false);
    rtoMs_ = std::min(rtoMs_ * 2, kMaxRtoMs);
    armRto();
}

void ArqSession::retransmitOldest(bool fast) {
    if (inFlight_.empty()) {
        return;
    }

    const Packet & packet = inFlight_.begin()->second;
    sendPacket(packet, kFlagData);
    ++stats_.packetsRetransmitted;

    if (fast) {
        ++stats_.fastRetransmits;
    }
}

}  // namespace mgkl
