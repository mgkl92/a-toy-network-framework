#include "mgkl/http/http_request_parser.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>

#include "mgkl/base/buffer.h"
#include "mgkl/http/http_request.h"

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

// 从完整头部中提取 Content-Length；chunked/重复且不一致 -> 错误状态
HttpRequestParser::Status ParseContentLength(const std::string& header,
                                             size_t& content_length) {
  content_length = 0;
  bool seen = false;
  size_t pos = header.find("\r\n");

  if (pos == std::string::npos) {
    return HttpRequestParser::Status::kBadRequest;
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
      return HttpRequestParser::Status::kBadRequest;
    }

    const std::string name = Lower(Trim(line.substr(0, colon)));
    const std::string value = Trim(line.substr(colon + 1));

    if (name == "transfer-encoding") {
      return HttpRequestParser::Status::kUnsupported;
    }

    if (name == "content-length") {
      char* end = nullptr;
      const unsigned long long parsed = std::strtoull(value.c_str(), &end, 10);

      if (value.empty() || end == value.c_str() || *end != '\0') {
        return HttpRequestParser::Status::kBadRequest;
      }

      if (seen && content_length != static_cast<size_t>(parsed)) {
        return HttpRequestParser::Status::kBadRequest;
      }

      content_length = static_cast<size_t>(parsed);
      seen = true;
    }
  }

  return HttpRequestParser::Status::kOk;
}

}  // namespace

HttpRequestParser::Status HttpRequestParser::ParseFrame(Buffer& buf,
                                                        std::string* raw) {
  if (buf.ReadableBytes() == 0) {
    return Status::kNeedMore;
  }

  const char* data = buf.Peek();
  const size_t available = buf.ReadableBytes();
  const char* end =
      std::search(data, data + available, kHeaderEnd, kHeaderEnd + 4);

  if (end == data + available) {
    if (available > kMaxHeaderBytes) {
      return Status::kHeadersTooLarge;
    }

    return Status::kNeedMore;
  }

  const size_t header_length = static_cast<size_t>(end - data) + 4;

  if (header_length > kMaxHeaderBytes) {
    return Status::kHeadersTooLarge;
  }

  const std::string header(data, header_length);
  size_t content_length = 0;
  const Status header_status = ParseContentLength(header, content_length);

  if (header_status != Status::kOk) {
    return header_status;
  }

  if (content_length > kMaxBodyBytes) {
    return Status::kBodyTooLarge;
  }

  const size_t total = header_length + content_length;

  if (available < total) {
    return Status::kNeedMore;
  }

  raw->assign(data, total);
  buf.Retrieve(total);
  return Status::kOk;
}

HttpRequestParser::Status HttpRequestParser::Parse(Buffer& buf,
                                                   HttpRequest* request) {
  std::string raw;
  const Status status = ParseFrame(buf, &raw);

  if (status != Status::kOk) {
    return status;
  }

  if (!request->Parse(raw)) {
    return Status::kBadRequest;
  }

  return Status::kOk;
}

}  // namespace mgkl
