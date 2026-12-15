#pragma once

#include <map>
#include <string>

namespace mgkl {

// 已解析的 HTTP/1.x 请求；header 名统一小写存储
class HttpRequest {
public:
    bool parse(const std::string & raw);

    const std::string & method() const {
        return method_;
    }

    const std::string & path() const {
        return path_;
    }

    const std::string & version() const {
        return version_;
    }

    const std::string & body() const {
        return body_;
    }

    bool keepAlive() const {
        return keepAlive_;
    }

    std::string header(const std::string & name) const;

    const std::map<std::string, std::string> & headers() const {
        return headers_;
    }

private:
    std::string method_;
    std::string path_;
    std::string version_;
    std::map<std::string, std::string> headers_;
    std::string body_;
    bool keepAlive_ = true;
};

}  // namespace mgkl
