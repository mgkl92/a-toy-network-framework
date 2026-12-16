#ifndef MGKL_INCLUDE_BUFFER_H_
#define MGKL_INCLUDE_BUFFER_H_

#include <assert.h>
#include <stddef.h>

#include <algorithm>
#include <string>
#include <vector>

namespace mgkl {

// | prependable bytes | readable bytes | writable bytes |
// 0               readerindex      writerindex        size
//
// prependable 中预留固定 kCheapPrepend
// 空间留作快速填充使用，用于解决可能的粘包问题或作为协议字段等 prependable
// bytes 中仅 kCheapPrepend ~ readerindex 空间 可用作当 writable bytes
// 空间不能够满足写操作时，可以将 readerindex 和 writerindex
// 进行腾挪以获取足够的写空间 即缓冲区中有足够可用的空间用于写操作，否则将扩容。
class Buffer {
 public:
  static constexpr size_t kCheapPrepend = 8;

  // 缓冲区初始大小
  static constexpr size_t kInitialSize = 1024;

  explicit Buffer(size_t initial_size = kInitialSize)
      : buffer_(kCheapPrepend + initial_size),
        reader_index_(kCheapPrepend),
        writer_index_(kCheapPrepend) {}

  // 缓冲区中可读数据字节数目
  size_t ReadableBytes() const { return writer_index_ - reader_index_; }

  // 缓冲区中可写数据字节数目
  size_t WritableBytes() const { return buffer_.size() - writer_index_; }

  // ？
  size_t PrependableBytes() const { return reader_index_; }

  // 缓冲区中可读数据的起始地址
  const char* Peek() const { return Begin() + reader_index_; }

  // 变更读指针
  void Retrieve(size_t len) {
    if (len < ReadableBytes()) {
      reader_index_ += len;
    } else {
      RetrieveAll();
    }
  }

  void RetrieveAll() {
    reader_index_ = kCheapPrepend;
    writer_index_ = kCheapPrepend;
  }

  // 从缓冲区中读取数据
  std::string RetrieveAsString(size_t len) {
    // 有足够的可读数据
    assert(len <= ReadableBytes());
    std::string result(Peek(), len);
    Retrieve(len);
    return result;
  }

  std::string RetrieveAllAsString() {
    return RetrieveAsString(ReadableBytes());
  }

  // 缓冲区扩容
  void EnsureWritableBytes(size_t len) {
    if (WritableBytes() < len) {
      MakeSpace(len);
    }
  }

  // 向缓冲区中追加数据
  void Append(const char* data, size_t len) {
    EnsureWritableBytes(len);
    std::copy(data, data + len, BeginWrite());
    writer_index_ += len;
  }

  char* BeginWrite() { return Begin() + writer_index_; }

  const char* BeginWrite() const { return Begin() + writer_index_; }

  ssize_t ReadFd(int fd, int* save_errno);

  ssize_t WriteFd(int fd, int* save_errno);

 private:
  // buffer 底层数组的首地址
  char* Begin() { return &(*buffer_.begin()); }

  const char* Begin() const { return &(*buffer_.begin()); }

  void MakeSpace(size_t len) {
    // 判断缓冲区中是否存在足够的剩余空间
    if (WritableBytes() + PrependableBytes() < len + kCheapPrepend) {
      buffer_.resize(writer_index_ + len);
    } else {
      size_t readable = ReadableBytes();

      // 对缓冲区中旧数据进行腾挪
      std::copy(Begin() + reader_index_, Begin() + writer_index_,
                Begin() + kCheapPrepend);
      reader_index_ = kCheapPrepend;
      writer_index_ = reader_index_ + readable;
    }
  }

  std::vector<char> buffer_;
  size_t reader_index_;
  size_t writer_index_;
};

}  // namespace mgkl

#endif  // MGKL_INCLUDE_BUFFER_H_
