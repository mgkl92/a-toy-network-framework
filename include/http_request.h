#ifndef MGKL_INCLUDE_HTTP_REQUEST_H_
#define MGKL_INCLUDE_HTTP_REQUEST_H_

#include <map>
#include <string>

namespace mgkl {

// 已解析的 HTTP/1.x 请求；header 名统一小写存储
class HttpRequest {
 public:
  bool Parse(const std::string& raw);

  const std::string& Method() const { return method_; }

  const std::string& Path() const { return path_; }

  const std::string& Version() const { return version_; }

  const std::string& Body() const { return body_; }

  bool KeepAlive() const { return keep_alive_; }

  std::string Header(const std::string& name) const;

  const std::map<std::string, std::string>& Headers() const { return headers_; }

 private:
  std::string method_;
  std::string path_;
  std::string version_;
  std::map<std::string, std::string> headers_;
  std::string body_;
  bool keep_alive_ = true;
};

}  // namespace mgkl

#endif  // MGKL_INCLUDE_HTTP_REQUEST_H_
