#ifndef MGKL_NET_TCP_CONNECTION_H_
#define MGKL_NET_TCP_CONNECTION_H_

#include <atomic>
#include <memory>
#include <optional>
#include <string>

#include "mgkl/base/any_address.h"
#include "mgkl/base/buffer.h"
#include "mgkl/base/non_copyable.h"
#include "mgkl/base/socket.h"
#include "mgkl/base/timestamp.h"
#include "mgkl/net/callbacks.h"
#include "mgkl/reactor/channel.h"
#include "mgkl/reactor/event_loop.h"

namespace mgkl {

class Channel;
class EventLoop;
class Socket;

class TcpConnection : NonCopyable,
                      public std::enable_shared_from_this<TcpConnection> {
  // 仅允许 TcpServer/TcpClient 创建：堆上 + shared_ptr 是 shared_from_this
  // 的前提， 栈上构造会让 enable_shared_from_this 成为 UB
  friend class TcpServer;
  friend class TcpClient;

 public:
  EventLoop* GetLoop() const { return loop_; }

  // 析构保持 public 以兼容 shared_ptr 内部 deleter 的实例化上下文；
  // 构造已私有化，栈对象 / 裸 new 均不可行，只能由 TcpServer/TcpClient 经
  // Create 产生
  ~TcpConnection();

  // 统一的连接工厂：补齐本地地址并构造 TcpConnection（TcpServer/TcpClient
  // 共用）
  static TcpConnectionPtr Create(EventLoop* loop, std::string name, int sockfd,
                                 const AnyAddress& peer_addr);

  const std::string& Name() const { return name_; }

  const AnyAddress& LocalAddress() const { return local_addr_; }

  const AnyAddress& PeerAddress() const { return peer_addr_; }

  bool Connected() const { return state_ == kConnected; }

  // 返回是否接受发送（未连接/写失败返回 false；跨线程排队成功返回 true）
  bool Send(const std::string& buf);

  void SendFile(int file_descriptor, off_t offset, size_t count);

  void Shutdown();

  // 强制双向关闭（线程安全）；已排队的发送会先尝试写出，随后关闭连接
  void ForceClose();

  void SetConnectionCallback(const ConnectionCallback& cb) {
    connection_callback_ = cb;
  }

  void SetMessageCallback(const MessageCallback& cb) { message_callback_ = cb; }

  void SetWriteCompleteCallback(const WriteCompleteCallback& cb) {
    write_complete_callback_ = cb;
  }

  void SetCloseCallback(const CloseCallback& cb) { close_callback_ = cb; }

  void SetHighWaterMarkCallback(const HighWaterMarkCallback& cb,
                                size_t high_water_mark) {
    high_water_mark_callback_ = cb;
    high_water_mark_ = high_water_mark;
  }

  void ConnectEstablished();

  void ConnectDestroyed();

 private:
  // 待发送文件任务（offset/count 描述剩余部分，file 负责 fd 生命周期）
  struct FileSendTask {
    std::shared_ptr<ScopedFd> file;
    off_t offset;
    size_t count;
  };

  TcpConnection(EventLoop* loop, const std::string& name_arg, int sockfd,
                const AnyAddress& local_addr, const AnyAddress& peer_addr);

  enum State { kConnecting, kConnected, kDisconnecting, kDisconnected };

  void SetState(State state) { state_ = state; }

  void HandleRead(Timestamp receive_time);

  void HandleWrite();

  void HandleClose();

  void HandleError();

  bool SendInLoop(const void* data, size_t len);

  void ShutdownInLoop();

  void ForceCloseInLoop();

  // file 封装待发送的文件 fd，shared_ptr 保证操作完成或废弃时 fd 被关闭
  void SendFileInLoop(const FileSendTask& task);

  void DeferFileSend(const FileSendTask& task);

  EventLoop* loop_;

  const std::string name_;

  std::atomic_int state_;

  bool reading_;

  std::unique_ptr<Socket> socket_;

  std::unique_ptr<Channel> channel_;

  const AnyAddress local_addr_;

  const AnyAddress peer_addr_;

  ConnectionCallback connection_callback_;

  MessageCallback message_callback_;

  WriteCompleteCallback write_complete_callback_;

  HighWaterMarkCallback high_water_mark_callback_;

  CloseCallback close_callback_;

  size_t high_water_mark_;

  Buffer input_buffer_;

  Buffer output_buffer_;

  // 输出缓冲排空后待续传的 SendFile 任务（由 HandleWrite 驱动）
  std::optional<FileSendTask> pending_file_send_;
};

}  // namespace mgkl

#endif  // MGKL_NET_TCP_CONNECTION_H_
