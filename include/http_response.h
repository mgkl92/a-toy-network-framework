#ifndef MGKL_INCLUDE_HTTP_RESPONSE_H_
#define MGKL_INCLUDE_HTTP_RESPONSE_H_

#include <map>
#include <string>
#include <utility>

namespace mgkl {

// HTTP/1.1 响应；header 名统一小写存储，ToString 补齐 Date/Content-Length
class HttpResponse {
 public:
  void SetStatus(int status) { status_ = status; }

  int Status() const { return status_; }

  void SetBody(std::string body) { body_ = std::move(body); }

  const std::string& Body() const { return body_; }

  void SetHeader(const std::string& name, const std::string& value);

  std::string Header(const std::string& name) const;

  void SetCloseConnection(bool close) { close_connection_ = close; }

  bool CloseConnection() const { return close_connection_; }

  std::string ToString() const;

 private:
  int status_ = 200;
  std::map<std::string, std::string> headers_;
  std::string body_;
  bool close_connection_ = false;
};

}  // namespace mgkl

#endif  // MGKL_INCLUDE_HTTP_RESPONSE_H_
