#include <arpa/inet.h>

#include <cstring>
#include <string>
#include <vector>

#include "doctest.h"

#include "mgkl/base/buffer.h"
#include "mgkl/base/timestamp.h"
#include "mgkl/codec/length_prefixed_codec.h"

namespace mgkl {

namespace {

void PutBe32(std::string& frame, size_t offset, uint32_t value) {
  uint32_t network = ::htonl(value);
  ::memcpy(&frame[offset], &network, sizeof(network));
}

std::string Frame(const LengthPrefixedCodec& codec, const CodecMessage& msg) {
  auto encoded = codec.Encode(msg);
  REQUIRE(encoded.has_value());
  return *encoded;
}

template <typename Callback>
bool DecodeOk(LengthPrefixedCodec& codec, Buffer& buf, Callback cb) {
  return codec.Decode(buf, Timestamp::Now(), cb) == CodecStatus::kOk;
}

}  // namespace

TEST_CASE("LengthPrefixedCodec encodes a big-endian frame header") {
  LengthPrefixedCodec codec;
  std::string frame = Frame(codec, CodecMessage{0x01020304u, "abc"});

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
  std::string f1 = Frame(codec, CodecMessage{7, "one"});
  std::string f2 = Frame(codec, CodecMessage{8, "two"});

  Buffer buf;
  buf.Append(f1.data(), f1.size());
  buf.Append(f2.data(), f2.size());

  std::vector<CodecMessage> got;
  CHECK(DecodeOk(codec, buf, [&got](const CodecMessage& msg, Timestamp) {
    got.push_back(msg);
  }));

  REQUIRE(got.size() == 2);
  CHECK(got[0].msg_id == 7);
  CHECK(got[0].payload == "one");
  CHECK(got[1].msg_id == 8);
  CHECK(got[1].payload == "two");
  CHECK(buf.ReadableBytes() == 0);
}

TEST_CASE("LengthPrefixedCodec waits for byte-split frames") {
  LengthPrefixedCodec codec;
  std::string frame = Frame(codec, CodecMessage{9, "hello"});

  Buffer buf;
  std::vector<CodecMessage> got;

  for (size_t i = 0; i < frame.size(); ++i) {
    buf.Append(frame.data() + i, 1);

    CHECK(DecodeOk(codec, buf, [&got](const CodecMessage& msg, Timestamp) {
      got.push_back(msg);
    }));

    if (i + 1 < frame.size()) {
      CHECK(got.empty());
    }
  }

  REQUIRE(got.size() == 1);
  CHECK(got[0].msg_id == 9);
  CHECK(got[0].payload == "hello");
  CHECK(buf.ReadableBytes() == 0);
}

TEST_CASE("LengthPrefixedCodec decodes an empty payload") {
  LengthPrefixedCodec codec;
  std::string frame = Frame(codec, CodecMessage{10, ""});

  Buffer buf;
  buf.Append(frame.data(), frame.size());

  std::vector<CodecMessage> got;
  CHECK(DecodeOk(codec, buf, [&got](const CodecMessage& msg, Timestamp) {
    got.push_back(msg);
  }));

  REQUIRE(got.size() == 1);
  CHECK(got[0].msg_id == 10);
  CHECK(got[0].payload.empty());
}

TEST_CASE("LengthPrefixedCodec returns complete frames before a corrupt one") {
  LengthPrefixedCodec codec;
  std::string good = Frame(codec, CodecMessage{11, "ok"});
  std::string bad = Frame(codec, CodecMessage{12, "bad"});
  bad[0] = 'X';

  Buffer buf;
  buf.Append(good.data(), good.size());
  buf.Append(bad.data(), bad.size());

  std::vector<CodecMessage> got;
  CHECK_FALSE(DecodeOk(codec, buf, [&got](const CodecMessage& msg, Timestamp) {
    got.push_back(msg);
  }));

  REQUIRE(got.size() == 1);
  CHECK(got[0].msg_id == 11);
  CHECK(got[0].payload == "ok");
  CHECK(buf.ReadableBytes() == bad.size());  // 坏帧保留给调用方关闭连接
}

TEST_CASE("LengthPrefixedCodec leaves a partial second frame buffered") {
  LengthPrefixedCodec codec;
  std::string f1 = Frame(codec, CodecMessage{13, "first"});
  std::string f2 = Frame(codec, CodecMessage{14, "second"});

  Buffer buf;
  buf.Append(f1.data(), f1.size());
  buf.Append(f2.data(), 5);  // 只到半个头部

  std::vector<CodecMessage> got;
  CHECK(DecodeOk(codec, buf, [&got](const CodecMessage& msg, Timestamp) {
    got.push_back(msg);
  }));

  REQUIRE(got.size() == 1);
  CHECK(got[0].msg_id == 13);
  CHECK(buf.ReadableBytes() == 5);

  buf.Append(f2.data() + 5, f2.size() - 5);
  CHECK(DecodeOk(codec, buf, [&got](const CodecMessage& msg, Timestamp) {
    got.push_back(msg);
  }));

  REQUIRE(got.size() == 2);
  CHECK(got[1].msg_id == 14);
  CHECK(got[1].payload == "second");
  CHECK(buf.ReadableBytes() == 0);
}

TEST_CASE("LengthPrefixedCodec rejects bad magic, version, and length") {
  LengthPrefixedCodec codec;
  const std::string good = Frame(codec, CodecMessage{1, "x"});

  SUBCASE("bad magic") {
    std::string frame = good;
    frame[0] = 'X';

    Buffer buf;
    buf.Append(frame.data(), frame.size());
    CHECK_FALSE(DecodeOk(codec, buf, [](const CodecMessage&, Timestamp) {}));
    CHECK(buf.ReadableBytes() == frame.size());  // 协议错误不消费
  }

  SUBCASE("bad version") {
    std::string frame = good;
    frame[4] = static_cast<char>(LengthPrefixedCodec::kVersion + 1);

    Buffer buf;
    buf.Append(frame.data(), frame.size());
    CHECK_FALSE(DecodeOk(codec, buf, [](const CodecMessage&, Timestamp) {}));
    CHECK(buf.ReadableBytes() == frame.size());
  }

  SUBCASE("payload length above limit") {
    std::string frame = Frame(codec, CodecMessage{1, ""});
    PutBe32(frame, 9, LengthPrefixedCodec::kMaxPayloadBytes + 1);

    Buffer buf;
    buf.Append(frame.data(), frame.size());
    CHECK_FALSE(DecodeOk(codec, buf, [](const CodecMessage&, Timestamp) {}));
    CHECK(buf.ReadableBytes() == frame.size());
  }

  SUBCASE("encode refuses oversized payload") {
    CodecMessage message;
    message.payload.resize(LengthPrefixedCodec::kMaxPayloadBytes + 1);
    CHECK_FALSE(codec.Encode(message).has_value());
  }
}

TEST_CASE("LengthPrefixedCodec reports typed decode errors") {
  LengthPrefixedCodec codec;
  Buffer bad_magic;
  const std::string frame = Frame(codec, CodecMessage{1, "x"});
  std::string corrupt = frame;
  corrupt[0] = 'X';
  bad_magic.Append(corrupt.data(), corrupt.size());
  CHECK(codec.Decode(bad_magic, Timestamp::Now(),
                     [](const CodecMessage&, Timestamp) {}) ==
        CodecStatus::kInvalidData);

  Buffer too_large;
  std::string huge = Frame(codec, CodecMessage{1, ""});
  PutBe32(huge, 9, LengthPrefixedCodec::kMaxPayloadBytes + 1);
  too_large.Append(huge.data(), huge.size());
  CHECK(codec.Decode(too_large, Timestamp::Now(),
                     [](const CodecMessage&, Timestamp) {}) ==
        CodecStatus::kMessageTooLarge);
}

}  // namespace mgkl
