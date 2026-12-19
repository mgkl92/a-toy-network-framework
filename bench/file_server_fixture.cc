// sendfile + backpressure + graceful-close fixture used by bench/tsan_stress.sh
// content is a deterministic pattern so no external md5 is needed
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "mgkl/base/buffer.h"
#include "mgkl/log/logger.h"
#include "mgkl/net/tcp_server.h"
#include "mgkl/reactor/signal_source.h"

using mgkl::AnyAddress;
using mgkl::Buffer;
using mgkl::EventLoop;
using mgkl::SignalSource;
using mgkl::TcpConnectionPtr;
using mgkl::TcpServer;
using mgkl::Timestamp;

static constexpr size_t kFileBytes = 1 << 20;

static void WritePatternFile(const char* path) {
  std::string data;
  data.resize(kFileBytes);
  for (size_t i = 0; i < data.size(); ++i)
    data[i] = static_cast<char>((i * 31 + 7) % 251);
  FILE* f = ::fopen(path, "wb");

  if (f == nullptr) {
    LOG_FATAL("open %s failed errno:%d", path, errno);
  }

  size_t written = ::fwrite(data.data(), 1, data.size(), f);
  int close_rc = ::fclose(f);

  if (written != data.size() || close_rc != 0) {
    LOG_FATAL("write %s failed errno:%d", path, errno);
  }
}

int main(int argc, char** argv) {
  int port = argc > 1 ? std::atoi(argv[1]) : 18081;
  const char* path = "/tmp/mgkl_pattern.bin";
  WritePatternFile(path);

  EventLoop loop;

  // signalfd：先于任何 IO 线程安装，子线程继承屏蔽掩码（见 SignalSource 注释）
  SignalSource shutdown(&loop, {SIGINT, SIGTERM},
                        [&loop](int) { loop.Quit(); });

  AnyAddress addr(static_cast<uint16_t>(port), "127.0.0.1");
  TcpServer server(&loop, addr, "fileserver");
  server.SetThreadNum(2);

  server.SetMessageCallback(
      [path](const TcpConnectionPtr& conn, Buffer* buf, Timestamp) {
        std::string msg = buf->RetrieveAllAsString();

        if (msg.find("SEND") != std::string::npos) {
          int fd = ::open(path, O_RDONLY);

          if (fd < 0) {
            LOG_ERROR("fixture: open %s failed errno:%d", path, errno);
            return;
          }

          struct stat st;

          if (::fstat(fd, &st) < 0) {
            LOG_ERROR("fixture: fstat %s failed errno:%d", path, errno);
            ::close(fd);
            return;
          }

          conn->SendFile(fd, 0, st.st_size);
        } else if (msg.find("BIG") != std::string::npos) {
          conn->Send(std::string(4u << 20, 'z'));
        } else if (msg.find("BYE") != std::string::npos) {
          conn->Shutdown();
        } else {
          conn->Send(msg);
        }
      });

  server.Start();
  loop.Loop();
  return 0;
}
