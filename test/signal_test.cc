#include <signal.h>

#include <map>

#include "doctest.h"

#include "mgkl/reactor/event_loop.h"
#include "mgkl/reactor/signal_source.h"

namespace mgkl {

namespace {

sigset_t CurrentMask() {
  sigset_t mask;
  ::sigemptyset(&mask);
  ::pthread_sigmask(SIG_BLOCK, nullptr, &mask);
  return mask;
}

}  // namespace

TEST_CASE("SignalSource delivers signals through the event loop") {
  EventLoop loop;
  std::map<int, int> hits;
  SignalSource src(&loop, {SIGUSR1, SIGUSR2}, [&hits, &loop](int sig) {
    ++hits[sig];

    if (hits[SIGUSR1] && hits[SIGUSR2]) {
      loop.Quit();
    }
  });

  loop.RunAfter(0.1, []() { ::raise(SIGUSR1); });
  loop.RunAfter(0.2, []() { ::raise(SIGUSR2); });
  loop.RunAfter(3.0, [&loop]() { loop.Quit(); });  // 兜底

  loop.Loop();

  CHECK(hits[SIGUSR1] == 1);
  CHECK(hits[SIGUSR2] == 1);
}

TEST_CASE("SignalSource restores the thread mask it found") {
  sigset_t usr1;
  ::sigemptyset(&usr1);
  ::sigaddset(&usr1, SIGUSR1);

  sigset_t original = CurrentMask();

  // 先人为屏蔽：析构应恢复"屏蔽"而不是无条件解除
  REQUIRE(::pthread_sigmask(SIG_BLOCK, &usr1, nullptr) == 0);

  {
    EventLoop loop;
    SignalSource src(&loop, {SIGUSR1}, [](int) {});
    sigset_t during = CurrentMask();
    CHECK(::sigismember(&during, SIGUSR1) == 1);
  }

  sigset_t after = CurrentMask();
  CHECK(::sigismember(&after, SIGUSR1) == 1);

  // 还原测试前的进程掩码，避免影响后续用例
  REQUIRE(::pthread_sigmask(SIG_SETMASK, &original, nullptr) == 0);
}
}  // namespace mgkl
