#include "doctest.h"
#include "Buffer.hpp"

#include <string>

using namespace mgkl;

TEST_CASE("Buffer initial state") {
    Buffer buf;

    CHECK(buf.readableBytes() == 0);
    CHECK(buf.prependableBytes() == Buffer::kCheapPrepend);
    CHECK(buf.writableBytes() >= Buffer::kInitialSize);
}

TEST_CASE("Buffer append and peek") {
    Buffer buf;
    std::string data = "hello mgkl";

    buf.append(data.data(), data.size());

    CHECK(buf.readableBytes() == data.size());
    CHECK(std::string(buf.peek(), buf.readableBytes()) == data);
}

TEST_CASE("Buffer retrieve moves reader") {
    Buffer buf;
    buf.append("abcdef", 6);

    CHECK(buf.retrieveAsString(3) == "abc");
    CHECK(buf.readableBytes() == 3);
    CHECK(buf.retrieveAllAsString() == "def");
    CHECK(buf.readableBytes() == 0);
    CHECK(buf.prependableBytes() == Buffer::kCheapPrepend);
}

TEST_CASE("Buffer grows beyond capacity preserving data") {
    Buffer buf(16);
    std::string big(100000, 'x');

    buf.append(big.data(), big.size());

    CHECK(buf.readableBytes() == big.size());
    CHECK(buf.retrieveAllAsString() == big);
}

TEST_CASE("Buffer compacts instead of always growing") {
    Buffer buf(64);
    std::string chunk(48, 'y');

    for (int i = 0; i < 100; ++i) {
        buf.append(chunk.data(), chunk.size());
        CHECK(buf.readableBytes() == chunk.size());
        buf.retrieveAll();
        CHECK(buf.prependableBytes() == Buffer::kCheapPrepend);
    }

    buf.ensureWritableBytes(1 << 16);
    CHECK(buf.writableBytes() >= (1u << 16));
}
