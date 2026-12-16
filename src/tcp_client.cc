#include "tcp_client.h"

#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "event_loop.h"
#include "logger.h"
#include "tcp_connection.h"

namespace mgkl {

TcpClient::TcpClient(EventLoop* loop, const AnyAddress& server_addr,
                     std::string name)
    : loop_(loop),
      name_(std::move(name)),
      connector_(std::make_shared<Connector>(loop, server_addr, name_)),
      retry_(false),
      connected_(false),
      connection_count_(0) {}

TcpClient::TcpClient(EventLoop* loop, const std::string& server_name,
                     std::string name)
    : loop_(loop),
      name_(std::move(name)),
      connector_(std::make_shared<Connector>(loop, server_name, name_)),
      retry_(false),
      connected_(false),
      connection_count_(0) {}

TcpClient::~TcpClient() {
  loop_->AssertInLoopThread();

  b_stop_flag_ = true;

  // 无论是否已连接都必须停 connector：清理 newConnection 回调可让
  // 自持引用的重试定时器在 loop 存活期内安全收尾（不再回调进 this）
  connector_->Stop();
  connector_->SetNewConnectionCallback(Connector::NewConnectionCallback());

  if (conn_ptr_) {
    TcpConnectionPtr conn = conn_ptr_;
    conn_ptr_.reset();
    conn->SetCloseCallback(CloseCallback());
    conn->ConnectDestroyed();
  }
}

bool TcpClient::Connected() const {
  // connPtr_ 是 loop 线程成员；用户线程只能读原子状态
  return connected_;
}

void TcpClient::Connect() {
  connector_->SetNewConnectionCallback(std::bind(&TcpClient::NewConnection,
                                                 this, std::placeholders::_1,
                                                 std::placeholders::_2));
  connector_->Start();
}

void TcpClient::Disconnect() {
  connected_ = false;

  if (conn_ptr_) {
    conn_ptr_->Shutdown();
  }
}

void TcpClient::NewConnection(int sockfd, const AnyAddress& peer_addr) {
  loop_->AssertInLoopThread();

  sockaddr_storage local;
  socklen_t len = sizeof(local);
  ::memset(&local, 0, sizeof(local));

  if (::getsockname(sockfd, (sockaddr*)&local, &len) < 0) {
    LOG_ERROR("TcpClient: getsockname failed");
  }

  ++connection_count_;
  AnyAddress local_addr(local);
  TcpConnectionPtr conn(
      new TcpConnection(loop_, name_ + "#" + std::to_string(connection_count_),
                        sockfd, local_addr, peer_addr));

  conn->SetConnectionCallback(connection_callback_);
  conn->SetMessageCallback(message_callback_);
  conn->SetWriteCompleteCallback(write_complete_callback_);
  conn->SetCloseCallback(
      std::bind(&TcpClient::RemoveConnection, this, std::placeholders::_1));

  conn_ptr_ = conn;
  connected_ = true;
  conn->ConnectEstablished();
}

void TcpClient::RemoveConnection(const TcpConnectionPtr& conn) {
  loop_->RunInLoop(std::bind(&TcpClient::RemoveConnectionInLoop, this, conn));
}

void TcpClient::RemoveConnectionInLoop(
    [[maybe_unused]] const TcpConnectionPtr& conn) {
  loop_->AssertInLoopThread();

  connected_ = false;
  conn_ptr_.reset();

  if (retry_ && !b_stop_flag_ && connector_) {
    connector_->Restart();
  }
}

}  // namespace mgkl
