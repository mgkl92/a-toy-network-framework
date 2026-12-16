#ifndef MGKL_INCLUDE_CURRENT_THREAD_H_
#define MGKL_INCLUDE_CURRENT_THREAD_H_

#include <sys/syscall.h>
#include <unistd.h>

namespace mgkl {

namespace current_thread {
extern __thread int t_cached_tid;

void CacheTid();

inline int Tid() {
  if (__builtin_expect(t_cached_tid == 0, 0)) {
    CacheTid();
  }

  return t_cached_tid;
}
}  // namespace current_thread

}  // namespace mgkl

#endif  // MGKL_INCLUDE_CURRENT_THREAD_H_
