#include "mgkl/http/http_request.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>

namespace mgkl {

namespace {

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

bool ParseContentLengthValue(const std::string& value, size_t& content_length) {
  if (value.empty()) {
    return false;
  }

  char* end = nullptr;
  const unsigned long long parsed = std::strtoull(value.c_str(), &end, 10);

  if (end == value.c_str() || *end != '\0') {
    return false;
  }

  content_length = static_cast<size_t>(parsed);
  return true;
}

}  // namespace

bool HttpRequest::Parse(const std::string& raw) {
  method_.clear();
  path_.clear();
  version_.clear();
  headers_.clear();
  body_.clear();
  keep_alive_ = true;

  const size_t header_end = raw.find("\r\n\r\n");

  if (header_end == std::string::npos) {
    return false;
  }

  const size_t line_end = raw.find("\r\n");

  if (line_end == std::string::npos || line_end > header_end) {
    return false;
  }

  const std::string request_line = raw.substr(0, line_end);
  const size_t first_space = request_line.find(' ');
  const size_t second_space = request_line.find(
      ' ', first_space == std::string::npos ? 0 : first_space + 1);

  if (first_space == std::string::npos || second_space == std::string::npos) {
    return false;
  }

  method_ = request_line.substr(0, first_space);
  path_ = request_line.substr(first_space + 1, second_space - first_space - 1);
  version_ = request_line.substr(second_space + 1);

  if (method_.empty() || path_.empty() ||
      version_.compare(0, 5, "HTTP/") != 0) {
    return false;
  }

  size_t pos = line_end + 2;

  while (pos < header_end) {
    const size_t eol = raw.find("\r\n", pos);

    if (eol == std::string::npos || eol > header_end) {
      return false;
    }

    const std::string line = raw.substr(pos, eol - pos);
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

    if (name.empty()) {
      return false;
    }

    const auto existing = headers_.find(name);

    if (existing != headers_.end() && name == "content-length") {
      size_t old_length = 0;
      size_t new_length = 0;

      if (!ParseContentLengthValue(existing->second, old_length) ||
          !ParseContentLengthValue(value, new_length) ||
          old_length != new_length) {
        return false;
      }
    }

    headers_[name] = value;
  }

  const auto transfer_encoding = headers_.find("transfer-encoding");

  if (transfer_encoding != headers_.end()) {
    return false;  // 本 toy 只支持 Content-Length
  }

  size_t content_length = 0;
  const auto content_length_it = headers_.find("content-length");

  if (content_length_it != headers_.end()) {
    if (!ParseContentLengthValue(content_length_it->second, content_length)) {
      return false;
    }
  }

  const size_t body_start = header_end + 4;

  if (raw.size() != body_start + content_length) {
    return false;
  }

  body_ = raw.substr(body_start);

  const std::string connection = Lower(Header("connection"));

  if (version_ == "HTTP/1.0") {
    keep_alive_ = (connection == "keep-alive");
  } else {
    keep_alive_ = (connection != "close");
  }

  return true;
}

std::string HttpRequest::Header(const std::string& name) const {
  const auto it = headers_.find(Lower(name));
  return it == headers_.end() ? std::string() : it->second;
}

}  // namespace mgkl
