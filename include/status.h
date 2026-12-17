#ifndef MGKL_INCLUDE_STATUS_H_
#define MGKL_INCLUDE_STATUS_H_

#include <cerrno>

namespace mgkl {

enum class ErrorCode {
  kOk,
  kInvalidArgument,
  kSocketCreate,
  kBind,
  kListen,
  kEventLoopInit,
  kTlsInit,
};

// 轻量错误返回：code 表示语义错误，error_number 保留系统 errno
struct Status {
  ErrorCode code = ErrorCode::kOk;
  int error_number = 0;

  bool Ok() const { return code == ErrorCode::kOk; }

  static Status Success() { return Status(); }

  static Status Failure(ErrorCode code, int error_number = 0) {
    Status status;
    status.code = code;
    status.error_number = error_number;
    return status;
  }
};

}  // namespace mgkl

#endif  // MGKL_INCLUDE_STATUS_H_
