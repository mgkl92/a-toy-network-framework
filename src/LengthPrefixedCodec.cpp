#include "LengthPrefixedCodec.hpp"
#include "Buffer.hpp"

#include <arpa/inet.h>

#include <cstring>

namespace mgkl {

namespace {

uint32_t load32(const char * p) {
    uint32_t value = 0;
    ::memcpy(&value, p, sizeof(value));
    return value;
}

void store32(char * p, uint32_t value) {
    uint32_t network = ::htonl(value);
    ::memcpy(p, &network, sizeof(network));
}

}  // namespace

bool LengthPrefixedCodec::decode(Buffer & buf, Timestamp receiveTime, const MessageCallback & cb) {
    while (buf.readableBytes() >= kHeaderBytes) {
        const char * p = buf.peek();
        const uint32_t magic = ::ntohl(load32(p));
        const uint8_t version = static_cast<uint8_t>(p[4]);
        const uint32_t msgId = ::ntohl(load32(p + 5));
        const uint32_t length = ::ntohl(load32(p + 9));

        if (magic != kMagic || version != kVersion || length > kMaxPayloadBytes) {
            return false;
        }

        if (buf.readableBytes() < kHeaderBytes + length) {
            return true;  // 半包：等下一次读取
        }

        buf.retrieve(kHeaderBytes);

        CodecMessage message;
        message.msgId = msgId;
        message.payload = buf.retrieveAsString(length);
        cb(message, receiveTime);
    }

    return true;
}

std::string LengthPrefixedCodec::encode(const CodecMessage & message) const {
    if (message.payload.size() > kMaxPayloadBytes) {
        return std::string();
    }

    std::string frame(kHeaderBytes, '\0');
    store32(&frame[0], kMagic);
    frame[4] = static_cast<char>(kVersion);
    store32(&frame[5], message.msgId);
    store32(&frame[9], static_cast<uint32_t>(message.payload.size()));
    frame.append(message.payload);
    return frame;
}

}  // namespace mgkl
