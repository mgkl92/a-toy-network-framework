#pragma once

#include "AnyAddress.hpp"
#include "NonCopyable.hpp"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace mgkl {

class DgramEndpoint;
class EventLoop;
class Timestamp;

// 简化可靠 UDP（ARQ）：单 peer 会话，消息按 MTU 分段
// - 滑动窗口 + 累积 ACK + 32 位 SACK 位图
// - RTO 指数退避重传；SACK 显示 3 个后续包到达时快速重传（每个 hole 一次）
// - 接收端按 seq 有序交付并在消息级重组
// 不做拥塞控制 / FEC / 流模式，也不与 KCP 线缆兼容。
// 线程契约：构造/析构/connect/send 均在所属 EventLoop 线程；回调同线程。
// 生命周期：消息回调中不得直接析构本对象（如需销毁，排队到下一轮 loop）。
// seq/msgId 按 uint32 递增，不处理回绕（toy 规模）。
class ArqSession: NonCopyable {
public:
    using MessageCallback = std::function<void(const std::string & message)>;

    struct Stats {
        uint64_t packetsSent = 0;
        uint64_t packetsReceived = 0;
        uint64_t packetsRetransmitted = 0;
        uint64_t fastRetransmits = 0;
        uint64_t rtoFires = 0;
        uint64_t messagesSent = 0;
        uint64_t messagesReceived = 0;
        uint64_t ackPacketsSent = 0;
    };

    ArqSession(EventLoop * loop, const AnyAddress & localAddr, std::string name);

    ~ArqSession();

    // 客户端设置目的地址；服务端可省略，首个合法报文会学习 peer
    void connect(const AnyAddress & peer);

    // 发送一条消息（自动分段）；peer 未知时丢弃并记日志
    void send(const std::string & message);

    void setMessageCallback(const MessageCallback & cb) {
        messageCallback_ = cb;
    }

    const AnyAddress & localAddress() const;

    Stats stats() const {
        return stats_;
    }

private:
    struct Packet {
        uint32_t seq = 0;
        uint32_t msgId = 0;
        uint16_t fragIndex = 0;
        uint16_t fragCount = 0;
        std::string payload;
    };

    struct Reassembly {
        uint16_t fragCount = 0;
        std::vector<std::string> fragments;
        std::vector<char> received;
        size_t receivedCount = 0;
    };

    void handleDatagram(const AnyAddress & from, const char * data, size_t len, Timestamp receiveTime);
    void processAck(uint32_t ack, uint32_t sack);
    void processData(const Packet & packet);
    void deliverFragment(const Packet & packet);
    void sendAck();
    void sendPacket(const Packet & packet, uint8_t flags);
    void pumpSend();
    void armRto();
    void ensureRto();
    void onRto();
    void retransmitOldest(bool fast);
    uint32_t sackBitmap() const;

    EventLoop * loop_;
    const std::string name_;
    std::unique_ptr<DgramEndpoint> endpoint_;

    MessageCallback messageCallback_;
    AnyAddress peer_;
    bool peerSet_;

    // 发送侧
    uint32_t nextSeq_;
    uint32_t lastAck_;
    uint32_t fastRetransmitSeq_;
    uint32_t nextMsgId_;
    int rtoMs_;
    uint64_t rtoTimerId_;
    std::deque<Packet> sendQueue_;
    std::map<uint32_t, Packet> inFlight_;

    // 接收侧
    uint32_t expectedSeq_;
    std::map<uint32_t, Packet> recvBuffer_;
    std::unordered_map<uint32_t, Reassembly> reassembly_;

    Stats stats_;
};

}  // namespace mgkl
