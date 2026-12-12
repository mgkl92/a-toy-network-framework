#include "Buffer.hpp"

#include <sys/socket.h>
#include <sys/uio.h>
#include <unistd.h>

namespace mgkl {

ssize_t Buffer::readFd(int fd, int * saveErrno) {
    // 64 kB
    char extrabuf[65536] = { 0 };

    /**
     * struct iovec {
     *      void * iov_base;
     *      size_t iov_len;
     * };
     */
    struct iovec vec[2];
    const size_t writable = writableBytes();

    // 可写空间
    vec[0].iov_base = begin() + writerIndex_;
    vec[0].iov_len = writable;

    // 栈空间
    vec[1].iov_base = extrabuf;
    vec[1].iov_len = sizeof(extrabuf);

    const int iovcnt = (writable < sizeof(extrabuf) ? 2 : 1);
    const ssize_t n = ::readv(fd, vec, iovcnt);

    if (n < 0) {
        *saveErrno = errno;
    } else if (static_cast<size_t>(n) <= writable) {
        writerIndex_ += n;
    } else {
        // extrabuf 中也写入了数据
        // 写入数据字节数为 n - writable 
        writerIndex_ = buffer_.size();
        append(extrabuf, n - writable);
    }

    return n;
}

ssize_t Buffer::writeFd(int fd, int * saveErrno) {
    // socket-oriented write: MSG_NOSIGNAL prevents SIGPIPE when the peer
    // has already closed (this library targets Linux sockets)
    ssize_t n = ::send(fd, peek(), readableBytes(), MSG_NOSIGNAL);

    if (n < 0) {
        *saveErrno = errno;
    }

    return n;
}

}  // namespace mgkl
