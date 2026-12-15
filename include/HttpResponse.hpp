#pragma once

#include <map>
#include <string>
#include <utility>

namespace mgkl {

// HTTP/1.1 响应；header 名统一小写存储，toString 补齐 Date/Content-Length
class HttpResponse {
public:
    void setStatus(int status) {
        status_ = status;
    }

    int status() const {
        return status_;
    }

    void setBody(std::string body) {
        body_ = std::move(body);
    }

    const std::string & body() const {
        return body_;
    }

    void setHeader(const std::string & name, const std::string & value);

    std::string header(const std::string & name) const;

    void setCloseConnection(bool close) {
        closeConnection_ = close;
    }

    bool closeConnection() const {
        return closeConnection_;
    }

    std::string toString() const;

private:
    int status_ = 200;
    std::map<std::string, std::string> headers_;
    std::string body_;
    bool closeConnection_ = false;
};

}  // namespace mgkl
