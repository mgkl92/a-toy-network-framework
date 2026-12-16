#include "tcp_server.h"

#include <netinet/in.h>
#include <signal.h>
#include <string.h>
#include <sys/socket.h>

#include <cstdio>
#include <functional>
#include <mutex>

#include "logger.h"
#include "tcp_connection.h"

namespace mgkl {

static EventLoop* CheckLoopNotNull(EventLoop* loop) {
  if (loop == nullptr) {
    LOG_FATAL("%s:%s:%d mainLoop is null!\n", __FILE__, __FUNCTION__, __LINE__);
  }
  return loop;
}

TcpServer::TcpServer(EventLoop* loop, const AnyAddress& listen_addr,
                     const std::string& name, Option option)
    : loop_(CheckLoopNotNull(loop)),
      ip_port_(listen_addr.ToIpPort()),
      name_(name),
      acceptor_(new Acceptor(loop, listen_addr, option == kReusePort)),
      thread_pool_(new EventLoopThreadPool(loop, name)),
      connection_callback_(),
      message_callback_(),
      num_threads_(0),
      started_(0),
      next_conn_id_(1) {
  acceptor_->SetNewConnectionCallback(std::bind(&TcpServer::NewConnection, this,
                                                std::placeholders::_1,
                                                std::placeholders::_2));
}

TcpServer::~TcpServer() {
  // connections_ 的不变式：只在 base loop
  // 线程修改（newConnection/removeConnectionInLoop
  // 均已断言），析构也必须满足同一前提
  loop_->AssertInLoopThread();

  for (auto& item : connections_) {
    TcpConnectionPtr conn(item.second);
    item.second.reset();

    // 摘除指回 *this 的裸指针回调，server 先于连接销毁也不会 UAF
    conn->SetCloseCallback(CloseCallback());
    conn->GetLoop()->RunInLoop(
        std::bind(&TcpConnection::ConnectDestroyed, conn));
  }
}

void TcpServer::SetThreadNum(int num_threads) {
  // 局部同名变量曾遮蔽成员，导致 numThreads_ 永远未初始化
  num_threads_ = num_threads;
  thread_pool_->SetThreadNum(num_threads_);
}

AnyAddress TcpServer::ListenAddress() const { return acceptor_->Address(); }

void TcpServer::Start() {
  if (started_.fetch_add(1) == 0) {
    // MSG_NOSIGNAL covers send()/writev() paths, but sendfile(2) has no
    // MSG flag, so ignore SIGPIPE once as defense in depth
    static std::once_flag sigpipe_once;
    std::call_once(sigpipe_once, []() { ::signal(SIGPIPE, SIG_IGN); });

    thread_pool_->Start(thread_init_callback_);
    loop_->RunInLoop(std::bind(&Acceptor::Listen, acceptor_.get()));
  }
}

void TcpServer::NewConnection(int sockfd, const AnyAddress& peer_addr) {
  loop_->AssertInLoopThread();

  EventLoop* io_loop = thread_pool_->GetNextLoop();

  char buf[64] = {0};
  snprintf(buf, sizeof buf, "-%s#%d", ip_port_.c_str(), next_conn_id_);
  ++next_conn_id_;

  std::string conn_name = name_ + buf;
  LOG_INFO("TcpServer::newConnection [%s] - new connection [%s] from %s\n",
           name_.c_str(), conn_name.c_str(), peer_addr.ToIpPort().c_str());

  sockaddr_storage local;
  ::memset(&local, 0, sizeof(local));
  socklen_t addrlen = sizeof(local);
  if (::getsockname(sockfd, (sockaddr*)&local, &addrlen) < 0) {
    LOG_ERROR("sockets::getLocalAddr");
  }

  AnyAddress local_addr(local);
  TcpConnectionPtr conn(
      new TcpConnection(io_loop, conn_name, sockfd, local_addr, peer_addr));

  connections_[conn_name] = conn;

  conn->SetConnectionCallback(connection_callback_);
  conn->SetMessageCallback(message_callback_);
  conn->SetWriteCompleteCallback(write_complete_callback_);
  conn->SetCloseCallback(
      std::bind(&TcpServer::RemoveConnection, this, std::placeholders::_1));

  io_loop->RunInLoop(std::bind(&TcpConnection::ConnectEstablished, conn));
}

void TcpServer::RemoveConnection(const TcpConnectionPtr& conn) {
  loop_->RunInLoop(std::bind(&TcpServer::RemoveConnectionInLoop, this, conn));
}

void TcpServer::RemoveConnectionInLoop(const TcpConnectionPtr& conn) {
  loop_->AssertInLoopThread();

  LOG_INFO("TcpServer::removeConnectionInLoop [%s] - connection %s\n",
           name_.c_str(), conn->Name().c_str());

  connections_.erase(conn->Name());
  EventLoop* io_loop = conn->GetLoop();
  io_loop->QueueInLoop(std::bind(&TcpConnection::ConnectDestroyed, conn));
}

}  // namespace mgkl
