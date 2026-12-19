#include "mgkl/base/current_thread.h"

namespace mgkl {

namespace current_thread {
// 线程局部变量
__thread int t_cached_tid = 0;

void CacheTid() {
  if (t_cached_tid == 0) {
    t_cached_tid = static_cast<pid_t>(::syscall(SYS_gettid));
  }
}
}  // namespace current_thread

}  // namespace mgkl
