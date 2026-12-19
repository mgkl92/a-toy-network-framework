#include "mgkl/base/buffer.h"

#include <string>

#include "doctest.h"

namespace mgkl {

TEST_CASE("Buffer initial state") {
  Buffer buf;

  CHECK(buf.ReadableBytes() == 0);
  CHECK(buf.PrependableBytes() == Buffer::kCheapPrepend);
  CHECK(buf.WritableBytes() >= Buffer::kInitialSize);
}

TEST_CASE("Buffer append and peek") {
  Buffer buf;
  std::string data = "hello mgkl";

  buf.Append(data.data(), data.size());

  CHECK(buf.ReadableBytes() == data.size());
  CHECK(std::string(buf.Peek(), buf.ReadableBytes()) == data);
}

TEST_CASE("Buffer retrieve moves reader") {
  Buffer buf;
  buf.Append("abcdef", 6);

  CHECK(buf.RetrieveAsString(3) == "abc");
  CHECK(buf.ReadableBytes() == 3);
  CHECK(buf.RetrieveAllAsString() == "def");
  CHECK(buf.ReadableBytes() == 0);
  CHECK(buf.PrependableBytes() == Buffer::kCheapPrepend);
}

TEST_CASE("Buffer grows beyond capacity preserving data") {
  Buffer buf(16);
  std::string big(100000, 'x');

  buf.Append(big.data(), big.size());

  CHECK(buf.ReadableBytes() == big.size());
  CHECK(buf.RetrieveAllAsString() == big);
}

TEST_CASE("Buffer compacts instead of always growing") {
  Buffer buf(64);
  std::string chunk(48, 'y');

  for (int i = 0; i < 100; ++i) {
    buf.Append(chunk.data(), chunk.size());
    CHECK(buf.ReadableBytes() == chunk.size());
    buf.RetrieveAll();
    CHECK(buf.PrependableBytes() == Buffer::kCheapPrepend);
  }

  buf.EnsureWritableBytes(1 << 16);
  CHECK(buf.WritableBytes() >= (1u << 16));
}
}  // namespace mgkl
