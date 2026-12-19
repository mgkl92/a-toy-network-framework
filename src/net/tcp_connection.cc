#include "mgkl/net/tcp_connection.h"

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/tcp.h>
#include <string.h>
#include <sys/sendfile.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#include <functional>
#include <string>

#include "mgkl/log/logger.h"

namespace mgkl {

static EventLoop* CheckLoopNotNull(EventLoop* loop) {
  if (!loop) {
    LOG_FATAL("%s:%s:%d mainLoop is null!\n", __FILE__, __FUNCTION__, __LINE__);
  }

  return loop;
}

TcpConnection::TcpConnection(EventLoop* loop, const std::string& name,
                             int sockfd, const AnyAddress& local_addr,
                             const AnyAddress& peer_addr)
    : loop_(CheckLoopNotNull(loop)),
      name_(name),
      state_(kConnecting),
      reading_(true),
      socket_(new Socket(sockfd)),
      channel_(new Channel(loop, sockfd)),
      local_addr_(local_addr),
      peer_addr_(peer_addr),
      high_water_mark_(64 * 1024 * 1024) {
  channel_->SetReadCallback(
      std::bind(&TcpConnection::HandleRead, this, std::placeholders::_1));
  channel_->SetWriteCallback(std::bind(&TcpConnection::HandleWrite, this));
  channel_->SetCloseCallback(std::bind(&TcpConnection::HandleClose, this));
  channel_->SetErrorCallback(std::bind(&TcpConnection::HandleError, this));

  LOG_INFO("TcpConnection::ctor[%s] at fd=%d\n", name_.c_str(), sockfd);

  socket_->SetKeepAlive(true);
}

TcpConnectionPtr TcpConnection::Create(EventLoop* loop, std::string name,
                                       int sockfd,
                                       const AnyAddress& peer_addr) {
  sockaddr_storage local;
  ::memset(&local, 0, sizeof(local));
  socklen_t addrlen = sizeof(local);

  if (::getsockname(sockfd, reinterpret_cast<sockaddr*>(&local), &addrlen) <
      0) {
    LOG_ERROR("TcpConnection::Create getsockname failed");
  }

  AnyAddress local_addr(local);
  return TcpConnectionPtr(
      new TcpConnection(loop, name, sockfd, local_addr, peer_addr));
}

TcpConnection::~TcpConnection() {
  // 连接必须经历 connectDestroyed/handleClose 才能析构
  assert(state_ == kDisconnected);

  LOG_INFO("TcpConnection::dtor[%s] at fd=%d state=%d\n", name_.c_str(),
           channel_->Fd(), (int)state_);
}

bool TcpConnection::Send(const std::string& buf) {
  if (state_ != kConnected) {
    return false;
  }

  if (loop_->IsInLoopThread()) {
    return SendInLoop(buf.c_str(), buf.size());
  }

  // cross-thread: the payload is copied into the lambda (the
  // caller's string may die before the loop runs it), and the
  // connection is kept alive via shared_from_this across the hop
  loop_->RunInLoop([conn = shared_from_this(), msg = buf]() {
    conn->SendInLoop(msg.data(), msg.size());
  });
  return true;
}

bool TcpConnection::SendInLoop(const void* data, size_t len) {
  loop_->AssertInLoopThread();

  ssize_t nwrote = 0;
  size_t remaining = len;
  bool fault_error = false;

  if (state_ == kDisconnected) {
    LOG_ERROR("disconnected, give up writing");
    return false;
  }

  if (!channel_->IsWriting() && output_buffer_.ReadableBytes() == 0) {
    nwrote = ::send(channel_->Fd(), data, len, MSG_NOSIGNAL);
    if (nwrote >= 0) {
      remaining = len - nwrote;
      if (remaining == 0 && write_complete_callback_) {
        loop_->QueueInLoop(
            std::bind(write_complete_callback_, shared_from_this()));
      }
    } else {
      nwrote = 0;
      if (errno != EWOULDBLOCK) {
        LOG_ERROR("TcpConnection::sendInLoop");
        if (errno == EPIPE || errno == ECONNRESET)  // SIGPIPE RESET
        {
          fault_error = true;
        }
      }
    }
  }

  if (!fault_error && remaining > 0) {
    const size_t old_len = output_buffer_.ReadableBytes();
    const bool crossed_high_water = high_water_mark_ > 0 &&
                                    old_len < high_water_mark_ &&
                                    old_len + remaining >= high_water_mark_;

    if (crossed_high_water) {
      // 输出积压时暂停读事件，把背压传回对端，排空后再恢复
      if (reading_) {
        reading_ = false;
        channel_->DisableReading();
      }

      if (high_water_mark_callback_) {
        loop_->QueueInLoop(std::bind(high_water_mark_callback_,
                                     shared_from_this(), old_len + remaining));
      }
    }

    output_buffer_.Append((char*)data + nwrote, remaining);
    if (!channel_->IsWriting()) {
      channel_->EnableWriting();
    }
  }

  return !fault_error;
}

void TcpConnection::Shutdown() {
  if (state_ == kConnected) {
    SetState(kDisconnecting);
    // pin the connection across the thread hop, same policy as send()
    loop_->RunInLoop([conn = shared_from_this()] { conn->ShutdownInLoop(); });
  }
}

void TcpConnection::ShutdownInLoop() {
  loop_->AssertInLoopThread();

  if (!channel_->IsWriting()) {
    socket_->ShutdownWrite();
  }
}

void TcpConnection::ForceClose() {
  if (state_ == kConnected || state_ == kDisconnecting) {
    SetState(kDisconnecting);
    loop_->RunInLoop([conn = shared_from_this()] { conn->ForceCloseInLoop(); });
  }
}

void TcpConnection::ForceCloseInLoop() {
  loop_->AssertInLoopThread();

  if (state_ == kConnected || state_ == kDisconnecting) {
    HandleClose();
  }
}

void TcpConnection::ConnectEstablished() {
  loop_->AssertInLoopThread();

  SetState(kConnected);
  channel_->Tie(shared_from_this());
  reading_ = true;
  channel_->EnableReading();

  if (connection_callback_) {
    connection_callback_(shared_from_this());
  }
}

void TcpConnection::ConnectDestroyed() {
  loop_->AssertInLoopThread();

  // kDisconnecting: shutdown() 已发出但 FIN/关闭事件尚未走完，服务器析构
  // 时也必须落到 kDisconnected，否则析构断言会触发
  if (state_ == kConnected || state_ == kDisconnecting) {
    SetState(kDisconnected);
    channel_->DisableAll();

    if (connection_callback_) {
      connection_callback_(shared_from_this());
    }
  }
}

void TcpConnection::HandleRead(Timestamp receive_time) {
  loop_->AssertInLoopThread();

  int saved_errno = 0;
  ssize_t n = input_buffer_.ReadFd(channel_->Fd(), &saved_errno);

  if (n > 0) {
    if (message_callback_) {
      message_callback_(shared_from_this(), &input_buffer_, receive_time);
    } else {
      // 无消息回调时丢弃数据，避免输入缓冲无界增长
      input_buffer_.RetrieveAll();
    }
  } else if (n == 0) {
    HandleClose();
  } else {
    errno = saved_errno;
    LOG_ERROR("TcpConnection::handleRead");

    HandleError();
  }
}

void TcpConnection::HandleWrite() {
  loop_->AssertInLoopThread();

  if (!channel_->IsWriting()) {
    LOG_ERROR("TcpConnection fd=%d is down, no more writing", channel_->Fd());
    return;
  }

  if (output_buffer_.ReadableBytes() > 0) {
    int saved_errno = 0;
    ssize_t n = output_buffer_.WriteFd(channel_->Fd(), &saved_errno);

    if (n > 0) {
      output_buffer_.Retrieve(n);
    } else if (!IsRetryableErrno(saved_errno)) {
      // 真实的写错误：必须停止监听 EPOLLOUT 并走关闭流程，否则会错误自旋
      LOG_ERROR("TcpConnection::HandleWrite fd=%d errno=%d", channel_->Fd(),
                saved_errno);
      pending_file_send_.reset();
      HandleClose();
      return;
    }
  }

  if (output_buffer_.ReadableBytes() == 0) {
    // 输出缓冲排空后，续传排队的 SendFile 任务
    if (pending_file_send_) {
      FileSendTask task = std::move(*pending_file_send_);
      pending_file_send_.reset();
      SendFileInLoop(task);
    }

    // task 若仍有剩余文件数据会重新置位 pendingFileSend_ 并保持 EPOLLOUT
    if (!pending_file_send_ && state_ != kDisconnected) {
      channel_->DisableWriting();

      if (state_ == kConnected && !reading_) {
        reading_ = true;
        channel_->EnableReading();
      }

      if (write_complete_callback_) {
        loop_->QueueInLoop(
            std::bind(write_complete_callback_, shared_from_this()));
      }
      if (state_ == kDisconnecting) {
        ShutdownInLoop();
      }
    }
  }
}

void TcpConnection::HandleClose() {
  loop_->AssertInLoopThread();

  if (state_ == kDisconnected) {
    // 同一连接的多次事件（EPOLLERR + EPOLLHUP 等）可能重复触发
    return;
  }

  LOG_INFO("TcpConnection::handleClose fd=%d state=%d\n", channel_->Fd(),
           (int)state_);

  pending_file_send_.reset();
  SetState(kDisconnected);
  channel_->DisableAll();

  TcpConnectionPtr conn_ptr(shared_from_this());
  if (connection_callback_) {
    connection_callback_(conn_ptr);
  }
  close_callback_(conn_ptr);
}

void TcpConnection::HandleError() {
  int optval;
  socklen_t optlen = sizeof(optval);
  int err = 0;

  if (::getsockopt(channel_->Fd(), SOL_SOCKET, SO_ERROR, &optval, &optlen) <
      0) {
    err = errno;
  } else {
    err = optval;
  }

  LOG_ERROR("TcpConnection::handleError name:%s - SO_ERROR:%d\n", name_.c_str(),
            err);

  // 错误连接不可继续使用，按关闭流程回收
  HandleClose();
}

void TcpConnection::SendFile(int file_descriptor, off_t offset, size_t count) {
  if (!Connected()) {
    LOG_ERROR("TcpConnection::SendFile - not connected");
    ::close(file_descriptor);
    return;
  }

  // ScopedFd 持有 fd，生命周期结束时（完成/丢弃/异常）统一关闭
  FileSendTask task{std::make_shared<ScopedFd>(file_descriptor), offset, count};

  loop_->RunInLoop(
      [conn = shared_from_this(), task]() { conn->SendFileInLoop(task); });
}

void TcpConnection::DeferFileSend(const FileSendTask& task) {
  if (pending_file_send_) {
    LOG_ERROR("TcpConnection::deferFileSend - overwrite pending file send");
  }
  pending_file_send_ = task;
  if (!channel_->IsWriting()) {
    channel_->EnableWriting();
  }
}

void TcpConnection::SendFileInLoop(const FileSendTask& task) {
  loop_->AssertInLoopThread();

  if (state_ != kConnected) {
    LOG_ERROR(
        "TcpConnection::sendFileInLoop - connection not usable, drop file "
        "send");
    return;
  }

  // 输出路径被占用时排队等待，由 HandleWrite 排空后驱动续传（避免忙轮询重入队）
  if (channel_->IsWriting() || output_buffer_.ReadableBytes() > 0) {
    DeferFileSend(task);
    return;
  }

  off_t offset = task.offset;
  ssize_t n = ::sendfile(socket_->Fd(), task.file->Fd(), &offset, task.count);

  if (n >= 0) {
    size_t remaining = task.count - static_cast<size_t>(n);

    if (remaining == 0) {
      if (write_complete_callback_) {
        loop_->QueueInLoop(
            std::bind(write_complete_callback_, shared_from_this()));
      }
    } else {
      // 短写：等待可写事件续传
      DeferFileSend(FileSendTask{task.file, offset, remaining});
    }
  } else if (IsRetryableErrno(errno)) {
    DeferFileSend(FileSendTask{task.file, offset, task.count});
  } else {
    LOG_ERROR("TcpConnection::sendFileInLoop errno=%d", errno);
    if (errno == EPIPE || errno == ECONNRESET) {
      HandleClose();
    }
  }
}

}  // namespace mgkl
