#include "http_codec.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>

#include "buffer.h"

namespace mgkl {

namespace {

const char kHeaderEnd[] = "\r\n\r\n";

std::string Lower(std::string value) {
  std::transform(
      value.begin(), value.end(), value.begin(),
      [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return value;
}

std::string Trim(const std::string& value) {
  const auto begin = value.find_first_not_of(" \t");
  const auto end = value.find_last_not_of(" \t");

  if (begin == std::string::npos) {
    return std::string();
  }

  return value.substr(begin, end - begin + 1);
}

// 从完整头部中提取 Content-Length；chunked/重复且不一致 -> false
bool ParseContentLength(const std::string& header, size_t& content_length) {
  content_length = 0;
  bool seen = false;
  size_t pos = header.find("\r\n");

  if (pos == std::string::npos) {
    return false;
  }

  pos += 2;  // 跳过 request/status line

  while (pos < header.size()) {
    const size_t eol = header.find("\r\n", pos);

    if (eol == std::string::npos) {
      break;
    }

    const std::string line = header.substr(pos, eol - pos);
    pos = eol + 2;

    if (line.empty()) {
      break;
    }

    const size_t colon = line.find(':');

    if (colon == std::string::npos) {
      return false;
    }

    const std::string name = Lower(Trim(line.substr(0, colon)));
    const std::string value = Trim(line.substr(colon + 1));

    if (name == "transfer-encoding") {
      return false;
    }

    if (name == "content-length") {
      char* end = nullptr;
      const unsigned long long parsed = std::strtoull(value.c_str(), &end, 10);

      if (value.empty() || end == value.c_str() || *end != '\0') {
        return false;
      }

      if (seen && content_length != static_cast<size_t>(parsed)) {
        return false;
      }

      content_length = static_cast<size_t>(parsed);
      seen = true;
    }
  }

  return true;
}

}  // namespace

bool HttpCodec::Decode(Buffer& buf, Timestamp receive_time,
                       const MessageCallback& cb) {
  while (buf.ReadableBytes() > 0) {
    const char* data = buf.Peek();
    const size_t available = buf.ReadableBytes();
    const char* end =
        std::search(data, data + available, kHeaderEnd, kHeaderEnd + 4);

    if (end == data + available) {
      // 头部还没收全；超过上限视为恶意/非法
      return available <= kMaxHeaderBytes;
    }

    const size_t header_length = static_cast<size_t>(end - data) + 4;

    if (header_length > kMaxHeaderBytes) {
      return false;
    }

    const std::string header(data, header_length);
    size_t content_length = 0;

    if (!ParseContentLength(header, content_length) ||
        content_length > kMaxBodyBytes) {
      return false;
    }

    const size_t total = header_length + content_length;

    if (available < total) {
      return true;  // body 半包
    }

    std::string raw(data, total);
    buf.Retrieve(total);
    cb(CodecMessage{0, std::move(raw)}, receive_time);
  }

  return true;
}

std::string HttpCodec::Encode(const CodecMessage& message) const {
  return message.payload;
}

}  // namespace mgkl
