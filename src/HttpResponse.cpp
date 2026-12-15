#include "HttpResponse.hpp"

#include <algorithm>
#include <cctype>
#include <ctime>

namespace mgkl {

namespace {

std::string lower(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return value;
}

const char * reasonPhrase(int status) {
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

std::string httpDate() {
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

void HttpResponse::setHeader(const std::string & name, const std::string & value) {
    headers_[lower(name)] = value;
}

std::string HttpResponse::header(const std::string & name) const {
    const auto it = headers_.find(lower(name));
    return it == headers_.end() ? std::string() : it->second;
}

std::string HttpResponse::toString() const {
    std::map<std::string, std::string> headers = headers_;

    if (headers.find("date") == headers.end()) {
        const std::string date = httpDate();

        if (!date.empty()) {
            headers["date"] = date;
        }
    }

    if (headers.find("content-length") == headers.end()) {
        headers["content-length"] = std::to_string(body_.size());
    }

    if (closeConnection_ && headers.find("connection") == headers.end()) {
        headers["connection"] = "close";
    }

    std::string out = "HTTP/1.1 " + std::to_string(status_) + " " + reasonPhrase(status_) + "\r\n";

    for (const auto & header : headers) {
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
