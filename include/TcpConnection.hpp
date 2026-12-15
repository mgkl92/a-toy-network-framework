#pragma once

#include "Callbacks.hpp"
#include "NonCopyable.hpp"
#include "AnyAddress.hpp"
#include "Buffer.hpp"
#include "Timestamp.hpp"
#include "Channel.hpp"
#include "EventLoop.hpp"
#include "Socket.hpp"

#include <memory>
#include <optional>
#include <string>
#include <atomic>

namespace mgkl {

class Channel;
class EventLoop;
class Socket;

class TcpConnection: NonCopyable, public std::enable_shared_from_this<TcpConnection> {
    // 仅允许 TcpServer/TcpClient 创建：堆上 + shared_ptr 是 shared_from_this 的前提，
    // 栈上构造会让 enable_shared_from_this 成为 UB
    friend class TcpServer;
    friend class TcpClient;

public:
    EventLoop * getLoop() const {
        return loop_;
    }

    // 析构保持 public 以兼容 shared_ptr 内部 deleter 的实例化上下文；
    // 构造已私有化，栈对象 / 裸 new 均不可行，只能由 TcpServer 产生
    ~TcpConnection();

    const std::string & name() const {
        return name_;
    }

    const AnyAddress & localAddress() const {
        return localAddr_;
    }

    const AnyAddress & peerAddress() const {
        return peerAddr_;
    }

    bool connected() const {
        return state_ == kConnected;
    }

    void send(const std::string & buf);

    void sendFile(int fileDescriptor, off_t offset, size_t count);

    void shutdown();

    // 强制双向关闭（线程安全）；已排队的发送会先尝试写出，随后关闭连接
    void forceClose();

    void setConnectionCallback(const ConnectionCallback & cb) {
        connectionCallback_ = cb;
    }

    void setMessageCallback(const MessageCallback & cb) {
        messageCallback_ = cb;
    }

    void setWriteCompleteCallback(const WriteCompleteCallback & cb) {
        writeCompleteCallback_ = cb;
    }

    void setCloseCallback(const CloseCallback & cb) {
        closeCallback_ = cb;
    }

    void setHighWaterMarkCallback(const HighWaterMarkCallback & cb, size_t highWaterMark) {
        highWaterMarkCallback_ = cb;
        highWaterMark_ = highWaterMark;
    }

    void connectEstablished();

    void connectDestroyed();

private:
    // 待发送文件任务（offset/count 描述剩余部分，file 负责 fd 生命周期）
    struct FileSendTask {
        std::shared_ptr<ScopedFd> file;
        off_t offset;
        size_t count;
    };

    TcpConnection(EventLoop * loop, const std::string & nameArg, int sockfd, const AnyAddress & localAddr, const AnyAddress & peerAddr);

    enum StateE {
        kConnecting,
        kConnected,
        kDisconnecting,
        kDisconnected
    };

    void setState(StateE state) {
        state_ = state;
    }

    void handleRead(Timestamp receiveTime);

    void handleWrite();

    void handleClose();

    void handleError();

    void sendInLoop(const void * data, size_t len);

    void shutdownInLoop();

    void forceCloseInLoop();

    // file 封装待发送的文件 fd，shared_ptr 保证操作完成或废弃时 fd 被关闭
    void sendFileInLoop(const FileSendTask & task);

    void deferFileSend(const FileSendTask & task);

    EventLoop * loop_;

    const std::string name_;

    std::atomic_int state_;

    bool reading_;

    std::unique_ptr<Socket> socket_;

    std::unique_ptr<Channel> channel_;

    const AnyAddress localAddr_;

    const AnyAddress peerAddr_;

    ConnectionCallback connectionCallback_;

    MessageCallback messageCallback_;

    WriteCompleteCallback writeCompleteCallback_;

    HighWaterMarkCallback highWaterMarkCallback_;

    CloseCallback closeCallback_;

    size_t highWaterMark_;

    Buffer inputBuffer_;

    Buffer outputBuffer_;

    // 输出缓冲排空后待续传的 sendFile 任务（由 handleWrite 驱动）
    std::optional<FileSendTask> pendingFileSend_;
};

}  // namespace mgkl
