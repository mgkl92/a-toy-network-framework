#include "HttpRequest.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>

namespace mgkl {

namespace {

std::string lower(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return value;
}

std::string trim(const std::string & value) {
    const auto begin = value.find_first_not_of(" \t");
    const auto end = value.find_last_not_of(" \t");

    if (begin == std::string::npos) {
        return std::string();
    }

    return value.substr(begin, end - begin + 1);
}

}  // namespace

bool HttpRequest::parse(const std::string & raw) {
    method_.clear();
    path_.clear();
    version_.clear();
    headers_.clear();
    body_.clear();
    keepAlive_ = true;

    const size_t headerEnd = raw.find("\r\n\r\n");

    if (headerEnd == std::string::npos) {
        return false;
    }

    const size_t lineEnd = raw.find("\r\n");

    if (lineEnd == std::string::npos || lineEnd > headerEnd) {
        return false;
    }

    const std::string requestLine = raw.substr(0, lineEnd);
    const size_t firstSpace = requestLine.find(' ');
    const size_t secondSpace = requestLine.find(' ', firstSpace == std::string::npos ? 0 : firstSpace + 1);

    if (firstSpace == std::string::npos || secondSpace == std::string::npos) {
        return false;
    }

    method_ = requestLine.substr(0, firstSpace);
    path_ = requestLine.substr(firstSpace + 1, secondSpace - firstSpace - 1);
    version_ = requestLine.substr(secondSpace + 1);

    if (method_.empty() || path_.empty() || version_.compare(0, 5, "HTTP/") != 0) {
        return false;
    }

    size_t pos = lineEnd + 2;

    while (pos < headerEnd) {
        const size_t eol = raw.find("\r\n", pos);

        if (eol == std::string::npos || eol > headerEnd) {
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

        const std::string name = lower(trim(line.substr(0, colon)));
        const std::string value = trim(line.substr(colon + 1));

        if (name.empty()) {
            return false;
        }

        headers_[name] = value;
    }

    const auto transferEncoding = headers_.find("transfer-encoding");

    if (transferEncoding != headers_.end()) {
        return false;  // 本 toy 只支持 Content-Length
    }

    size_t contentLength = 0;
    const auto contentLengthIt = headers_.find("content-length");

    if (contentLengthIt != headers_.end()) {
        const std::string & value = contentLengthIt->second;

        if (value.empty()) {
            return false;
        }

        char * end = nullptr;
        contentLength = static_cast<size_t>(std::strtoull(value.c_str(), &end, 10));

        if (end == value.c_str() || *end != '\0') {
            return false;
        }
    }

    const size_t bodyStart = headerEnd + 4;

    if (raw.size() != bodyStart + contentLength) {
        return false;
    }

    body_ = raw.substr(bodyStart);

    const std::string connection = lower(header("connection"));

    if (version_ == "HTTP/1.0") {
        keepAlive_ = (connection == "keep-alive");
    } else {
        keepAlive_ = (connection != "close");
    }

    return true;
}

std::string HttpRequest::header(const std::string & name) const {
    const auto it = headers_.find(lower(name));
    return it == headers_.end() ? std::string() : it->second;
}

}  // namespace mgkl
