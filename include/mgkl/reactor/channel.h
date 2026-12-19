#ifndef MGKL_REACTOR_CHANNEL_H_
#define MGKL_REACTOR_CHANNEL_H_

#include <functional>
#include <memory>

#include "mgkl/base/non_copyable.h"
#include "mgkl/base/timestamp.h"

namespace mgkl {

// 使用前置类型声明，在实际 C++ 文件中包含相应的头文件，能够减少头文件内容的暴露
class EPollPoller;
class EventLoop;
class Poller;

// 封装 fd 及 OS 无关的读写/关闭/错误事件；Poller 适配器负责把本地事件
// 翻译成 Channel::k*Event 位图。Poller 通过 friend 访问注册簿记。
class Channel : NonCopyable {
 public:
  using EventCallback = std::function<void()>;

  using ReadEventCallback = std::function<void(Timestamp)>;

  Channel(EventLoop* loop, int fd);

  ~Channel();

  // 事件处理
  void HandleEvent(Timestamp receive_time);

  // 设置回调函数
  void SetReadCallback(ReadEventCallback rcb) {
    read_callback_ = std::move(rcb);
  }

  void SetWriteCallback(EventCallback wcb) { write_callback_ = std::move(wcb); }

  void SetCloseCallback(EventCallback ccb) { close_callback_ = std::move(ccb); }

  void SetErrorCallback(EventCallback ecb) { error_callback_ = std::move(ecb); }

  // 防止当前 Channel 被手动移除后，Channel 对象还在执行回调函数
  // 使用 shared_ptr + weak_ptr 避免形成循环引用
  void Tie(const std::shared_ptr<void>&);

  int Fd() const { return fd_; }

  // 启用/禁用事件
  void EnableReading() {
    events_ |= kReadEvent;
    Update();
  }

  void DisableReading() {
    events_ &= ~kReadEvent;
    Update();
  }

  void EnableWriting() {
    events_ |= kWriteEvent;
    Update();
  }

  void DisableWriting() {
    events_ &= ~kWriteEvent;
    Update();
  }

  // 禁用所有事件
  void DisableAll() {
    events_ = kNoneEvent;
    Update();
  }

  // 返回 sockfd 当前事件状态
  bool IsNoneEvent() const { return events_ == kNoneEvent; }

  bool IsWriting() const { return events_ & kWriteEvent; }

  bool IsReading() const { return events_ & kReadEvent; }

  // Channel 所属 EventLoop
  EventLoop* OwnerLoop() { return loop_; }

  // 通过本 Channel 所属 EventLoop 移除该 Channel
  void Remove();

 private:
  friend class EPollPoller;
  friend class Poller;

  // Poller 使用的注册簿记接口（不暴露给 Channel 使用者）
  int Events() const { return events_; }

  void SetRevents(int revents) { revents_ = revents; }

  int Index() const { return index_; }

  void SetIndex(int index) { index_ = index; }

  // 通过 Channel 所属 EventLoop 中的 Poller 进行事件注册
  void Update();

  // 事件处理
  void HandleEventWithGuard(Timestamp receive_time);

  static constexpr int kNoneEvent = 0x00;
  static constexpr int kReadEvent = 0x01;
  static constexpr int kWriteEvent = 0x02;
  static constexpr int kCloseEvent = 0x04;
  static constexpr int kErrorEvent = 0x08;

  // fd 所属事件循环对象
  EventLoop* loop_;

  // Poller 监听的 fd
  // 或者用于 Main Reator 标识 Sub Reactor 的唤醒 eventfd
  const int fd_;

  // fd 感兴趣事件集合
  int events_;

  // Poller 监听到的具体事件的集合
  int revents_;

  // 记录当前 Channel 与 Poller 之间的关系
  // kNew = -1, kAdded = 1, kDeleted = 2
  int index_;

  std::weak_ptr<void> tie_;
  bool tied_;

  // 存储事件发生后相应的回调函数
  // Channel 根据 Poller 返回的事件集合来执行回调函数
  ReadEventCallback read_callback_;
  EventCallback write_callback_;
  EventCallback close_callback_;
  EventCallback error_callback_;
};

}  // namespace mgkl

#endif  // MGKL_REACTOR_CHANNEL_H_
