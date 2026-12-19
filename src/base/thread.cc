#include "mgkl/base/thread.h"

#include <assert.h>
#include <semaphore.h>

#include <memory>

#include "mgkl/base/current_thread.h"

namespace mgkl {

std::atomic_int Thread::num_created_(0);

Thread::Thread(ThreadFunc func, const std::string& name)
    : started_(false),
      joined_(false),
      tid_(0),
      func_(std::move(func)),
      name_(name) {}

Thread::~Thread() {
  // 确保在销毁线程对象前对其调用 join() 或者 detach()
  if (started_ && !joined_) {
    thread_->detach();
  }
}

void Thread::Start() {
  assert(!started_);

  started_ = true;

  // 信号量
  sem_t sem;
  sem_init(&sem, false, 0);

  thread_ = std::shared_ptr<std::thread>(new std::thread([&]() {
    tid_ = current_thread::Tid();
    sem_post(&sem);
    func_();
  }));

  // 因为线程之间执行无序，所以需要等待 tid_ 的生成
  sem_wait(&sem);
  sem_destroy(&sem);
}

void Thread::Join() {
  if (thread_ && !joined_) {
    joined_ = true;
    thread_->join();
  }
}

void Thread::SetDefaultName() {
  int num = ++num_created_;
  if (name_.empty()) {
    char buf[32] = {0};
    snprintf(buf, sizeof(buf), "Thread%d", num);
    name_ = buf;
  }
}

}  // namespace mgkl
