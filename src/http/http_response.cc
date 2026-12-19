#include "mgkl/http/http_response.h"

#include <algorithm>
#include <cctype>
#include <ctime>

namespace mgkl {

namespace {

std::string Lower(std::string value) {
  std::transform(
      value.begin(), value.end(), value.begin(),
      [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return value;
}

const char* ReasonPhrase(int status) {
  switch (status) {
    case 200:
      return "OK";
    case 201:
      return "Created";
    case 204:
      return "No Content";
    case 400:
      return "Bad Request";
    case 404:
      return "Not Found";
    case 405:
      return "Method Not Allowed";
    case 413:
      return "Payload Too Large";
    case 431:
      return "Request Header Fields Too Large";
    case 500:
      return "Internal Server Error";
    default:
      return "Unknown";
  }
}

std::string HttpDate() {
  char buf[64];
  const std::time_t now = std::time(nullptr);
  std::tm tm;
  ::gmtime_r(&now, &tm);

  if (std::strftime(buf, sizeof(buf), "%a, %d %b %Y %H:%M:%S GMT", &tm) == 0) {
    return std::string();
  }

  return buf;
}

}  // namespace

void HttpResponse::SetHeader(const std::string& name,
                             const std::string& value) {
  headers_[Lower(name)] = value;
}

std::string HttpResponse::Header(const std::string& name) const {
  const auto it = headers_.find(Lower(name));
  return it == headers_.end() ? std::string() : it->second;
}

std::string HttpResponse::ToString() const {
  std::map<std::string, std::string> headers = headers_;

  if (headers.find("date") == headers.end()) {
    const std::string date = HttpDate();

    if (!date.empty()) {
      headers["date"] = date;
    }
  }

  if (headers.find("content-length") == headers.end()) {
    headers["content-length"] = std::to_string(body_.size());
  }

  if (close_connection_ && headers.find("connection") == headers.end()) {
    headers["connection"] = "close";
  }

  std::string out = "HTTP/1.1 " + std::to_string(status_) + " " +
                    ReasonPhrase(status_) + "\r\n";

  for (const auto& header : headers) {
    out += header.first;
    out += ": ";
    out += header.second;
    out += "\r\n";
  }

  out += "\r\n";
  out += body_;
  return out;
}

}  // namespace mgkl
