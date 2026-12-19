#include "mgkl/reactor/event_loop.h"

#include <atomic>
#include <future>
#include <thread>

#include "doctest.h"

#include "mgkl/reactor/event_loop_thread.h"

namespace mgkl {

TEST_CASE("runInLoop executes immediately on loop thread") {
  EventLoop loop;
  int hits = 0;

  loop.RunInLoop([&hits]() { ++hits; });

  CHECK(hits == 1);
}

TEST_CASE("quit before loop makes loop return immediately") {
  EventLoop loop;

  loop.Quit();
  loop.Loop();
}

TEST_CASE("pending functors drained after quit") {
  EventLoop loop;
  std::atomic_int hits{0};

  loop.QueueInLoop([&hits]() { ++hits; });
  loop.Quit();
  loop.Loop();

  CHECK(hits == 1);
}

TEST_CASE("cross-thread queueInLoop wakes the running loop") {
  std::promise<EventLoop*> ready;
  std::atomic_int hits{0};

  std::thread worker([&ready, &hits]() {
    EventLoop loop;
    ready.set_value(&loop);
    loop.Loop();
    CHECK(hits == 1);
  });

  EventLoop* loop = ready.get_future().get();
  std::promise<void> ran;
  loop->QueueInLoop([&hits, &ran]() {
    ++hits;
    ran.set_value();
  });
  ran.get_future().wait();

  loop->Quit();
  worker.join();

  CHECK(hits == 1);
}

TEST_CASE("EventLoopThread startLoop and destruction") {
  EventLoopThread elt;
  EventLoop* loop = elt.StartLoop();
  REQUIRE(loop != nullptr);

  std::promise<int> done;
  loop->RunInLoop([&done]() { done.set_value(42); });

  CHECK(done.get_future().get() == 42);
  // ~EventLoopThread 会 quit 并 join
}

namespace {

class FakePoller : public Poller {
 public:
  explicit FakePoller(EventLoop* loop) : Poller(loop) {}

  Timestamp Poll(int, ChannelList*) override { return Timestamp::Now(); }

  void UpdateChannel(Channel*) override {}

  void RemoveChannel(Channel*) override {}
};

}  // namespace

TEST_CASE("EventLoop accepts an injected Poller backend") {
  EventLoop loop([](EventLoop* owner) {
    return std::unique_ptr<Poller>(new FakePoller(owner));
  });

  loop.Quit();
  loop.Loop();
}

TEST_CASE("EventLoop Poster is cross-thread safe and closes on destruction") {
  std::promise<EventLoop*> ready;
  std::shared_ptr<EventLoop::Poster> poster;
  std::atomic_int hits{0};

  std::thread worker([&]() {
    {
      EventLoop loop;
      poster = loop.GetPoster();
      ready.set_value(&loop);
      loop.Loop();
    }
  });

  EventLoop* loop = ready.get_future().get();
  std::promise<void> ran;
  CHECK(poster->Post([&hits, &ran]() {
    ++hits;
    ran.set_value();
  }));
  ran.get_future().wait();
  CHECK(hits == 1);

  loop->Quit();
  worker.join();

  CHECK_FALSE(poster->Post([]() {}));
}

TEST_CASE("EventLoop reports poller factory failure") {
  EventLoop loop([](EventLoop*) { return std::unique_ptr<Poller>(); });

  CHECK_FALSE(loop.Ok());
  CHECK(loop.Error().code == ErrorCode::kEventLoopInit);
  loop.Loop();
}

}  // namespace mgkl
