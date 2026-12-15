#include "doctest.h"
#include "Buffer.hpp"
#include "LengthPrefixedCodec.hpp"
#include "Timestamp.hpp"

#include <arpa/inet.h>

#include <cstring>
#include <string>
#include <vector>

using namespace mgkl;

namespace {

void putBe32(std::string & frame, size_t offset, uint32_t value) {
    uint32_t network = ::htonl(value);
    ::memcpy(&frame[offset], &network, sizeof(network));
}

}  // namespace

TEST_CASE("LengthPrefixedCodec encodes a big-endian frame header") {
    LengthPrefixedCodec codec;
    std::string frame = codec.encode(CodecMessage { 0x01020304u, "abc" });

    REQUIRE(frame.size() == LengthPrefixedCodec::kHeaderBytes + 3);
    CHECK(static_cast<unsigned char>(frame[0]) == 0x4D);  // 'M'
    CHECK(static_cast<unsigned char>(frame[1]) == 0x47);  // 'G'
    CHECK(static_cast<unsigned char>(frame[2]) == 0x4B);  // 'K'
    CHECK(static_cast<unsigned char>(frame[3]) == 0x4C);  // 'L'
    CHECK(static_cast<unsigned char>(frame[4]) == LengthPrefixedCodec::kVersion);
    CHECK(static_cast<unsigned char>(frame[5]) == 0x01);
    CHECK(static_cast<unsigned char>(frame[6]) == 0x02);
    CHECK(static_cast<unsigned char>(frame[7]) == 0x03);
    CHECK(static_cast<unsigned char>(frame[8]) == 0x04);
    CHECK(static_cast<unsigned char>(frame[9]) == 0x00);
    CHECK(static_cast<unsigned char>(frame[10]) == 0x00);
    CHECK(static_cast<unsigned char>(frame[11]) == 0x00);
    CHECK(static_cast<unsigned char>(frame[12]) == 0x03);
    CHECK(frame.substr(LengthPrefixedCodec::kHeaderBytes) == "abc");
}

TEST_CASE("LengthPrefixedCodec decodes multiple frames from one buffer") {
    LengthPrefixedCodec codec;
    std::string f1 = codec.encode(CodecMessage { 7, "one" });
    std::string f2 = codec.encode(CodecMessage { 8, "two" });

    Buffer buf;
    buf.append(f1.data(), f1.size());
    buf.append(f2.data(), f2.size());

    std::vector<CodecMessage> got;
    CHECK(codec.decode(buf, Timestamp::now(), [&got](const CodecMessage & msg, Timestamp) {
        got.push_back(msg);
    }));

    REQUIRE(got.size() == 2);
    CHECK(got[0].msgId == 7);
    CHECK(got[0].payload == "one");
    CHECK(got[1].msgId == 8);
    CHECK(got[1].payload == "two");
    CHECK(buf.readableBytes() == 0);
}

TEST_CASE("LengthPrefixedCodec waits for byte-split frames") {
    LengthPrefixedCodec codec;
    std::string frame = codec.encode(CodecMessage { 9, "hello" });

    Buffer buf;
    std::vector<CodecMessage> got;

    for (size_t i = 0; i < frame.size(); ++i) {
        buf.append(frame.data() + i, 1);

        CHECK(codec.decode(buf, Timestamp::now(), [&got](const CodecMessage & msg, Timestamp) {
            got.push_back(msg);
        }));

        if (i + 1 < frame.size()) {
            CHECK(got.empty());
        }
    }

    REQUIRE(got.size() == 1);
    CHECK(got[0].msgId == 9);
    CHECK(got[0].payload == "hello");
    CHECK(buf.readableBytes() == 0);
}

TEST_CASE("LengthPrefixedCodec decodes an empty payload") {
    LengthPrefixedCodec codec;
    std::string frame = codec.encode(CodecMessage { 10, "" });

    Buffer buf;
    buf.append(frame.data(), frame.size());

    std::vector<CodecMessage> got;
    CHECK(codec.decode(buf, Timestamp::now(), [&got](const CodecMessage & msg, Timestamp) {
        got.push_back(msg);
    }));

    REQUIRE(got.size() == 1);
    CHECK(got[0].msgId == 10);
    CHECK(got[0].payload.empty());
}

TEST_CASE("LengthPrefixedCodec returns complete frames before a corrupt one") {
    LengthPrefixedCodec codec;
    std::string good = codec.encode(CodecMessage { 11, "ok" });
    std::string bad = codec.encode(CodecMessage { 12, "bad" });
    bad[0] = 'X';

    Buffer buf;
    buf.append(good.data(), good.size());
    buf.append(bad.data(), bad.size());

    std::vector<CodecMessage> got;
    CHECK_FALSE(codec.decode(buf, Timestamp::now(), [&got](const CodecMessage & msg, Timestamp) {
        got.push_back(msg);
    }));

    REQUIRE(got.size() == 1);
    CHECK(got[0].msgId == 11);
    CHECK(got[0].payload == "ok");
    CHECK(buf.readableBytes() == bad.size());  // 坏帧保留给调用方关闭连接
}

TEST_CASE("LengthPrefixedCodec leaves a partial second frame buffered") {
    LengthPrefixedCodec codec;
    std::string f1 = codec.encode(CodecMessage { 13, "first" });
    std::string f2 = codec.encode(CodecMessage { 14, "second" });

    Buffer buf;
    buf.append(f1.data(), f1.size());
    buf.append(f2.data(), 5);  // 只到半个头部

    std::vector<CodecMessage> got;
    CHECK(codec.decode(buf, Timestamp::now(), [&got](const CodecMessage & msg, Timestamp) {
        got.push_back(msg);
    }));

    REQUIRE(got.size() == 1);
    CHECK(got[0].msgId == 13);
    CHECK(buf.readableBytes() == 5);

    buf.append(f2.data() + 5, f2.size() - 5);
    CHECK(codec.decode(buf, Timestamp::now(), [&got](const CodecMessage & msg, Timestamp) {
        got.push_back(msg);
    }));

    REQUIRE(got.size() == 2);
    CHECK(got[1].msgId == 14);
    CHECK(got[1].payload == "second");
    CHECK(buf.readableBytes() == 0);
}

TEST_CASE("LengthPrefixedCodec rejects bad magic, version, and length") {
    LengthPrefixedCodec codec;
    const std::string good = codec.encode(CodecMessage { 1, "x" });

    SUBCASE("bad magic") {
        std::string frame = good;
        frame[0] = 'X';

        Buffer buf;
        buf.append(frame.data(), frame.size());
        CHECK_FALSE(codec.decode(buf, Timestamp::now(), [](const CodecMessage &, Timestamp) {}));
        CHECK(buf.readableBytes() == frame.size());  // 协议错误不消费
    }

    SUBCASE("bad version") {
        std::string frame = good;
        frame[4] = static_cast<char>(LengthPrefixedCodec::kVersion + 1);

        Buffer buf;
        buf.append(frame.data(), frame.size());
        CHECK_FALSE(codec.decode(buf, Timestamp::now(), [](const CodecMessage &, Timestamp) {}));
        CHECK(buf.readableBytes() == frame.size());
    }

    SUBCASE("payload length above limit") {
        std::string frame = codec.encode(CodecMessage { 1, "" });
        putBe32(frame, 9, LengthPrefixedCodec::kMaxPayloadBytes + 1);

        Buffer buf;
        buf.append(frame.data(), frame.size());
        CHECK_FALSE(codec.decode(buf, Timestamp::now(), [](const CodecMessage &, Timestamp) {}));
        CHECK(buf.readableBytes() == frame.size());
    }

    SUBCASE("encode refuses oversized payload") {
        CodecMessage message;
        message.payload.resize(LengthPrefixedCodec::kMaxPayloadBytes + 1);
        CHECK(codec.encode(message).empty());
    }
}
