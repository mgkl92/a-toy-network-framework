#ifndef MGKL_BASE_THREAD_H_
#define MGKL_BASE_THREAD_H_

#include <unistd.h>

#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <thread>

#include "mgkl/base/non_copyable.h"

namespace mgkl {

class Thread : NonCopyable {
 public:
  // 后续通过 std::bind 进行参数绑定
  using ThreadFunc = std::function<void()>;

  explicit Thread(ThreadFunc func, const std::string& name = std::string());

  ~Thread();

  void Start();

  void Join();

  bool Started() { return started_; }

  pid_t Tid() const { return tid_; }

  const std::string& Name() const { return name_; }

  static int NumCreated() { return num_created_; }

 private:
  void SetDefaultName();

  bool started_;

  bool joined_;

  std::shared_ptr<std::thread> thread_;

  // 线程 id
  pid_t tid_;

  // 线程函数
  ThreadFunc func_;

  // 线程名称
  std::string name_;

  static std::atomic_int num_created_;
};

}  // namespace mgkl

#endif  // MGKL_BASE_THREAD_H_
