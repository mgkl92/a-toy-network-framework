#include <dirent.h>
#include <sys/stat.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "doctest.h"

#include "mgkl/log/async_logging.h"
#include "mgkl/log/log_file.h"
#include "mgkl/log/logger.h"
#include "mgkl/reactor/event_loop.h"

namespace mgkl {

namespace {

std::string TestDir(const char* tag) {
  std::string dir = std::string("/tmp/mgkl-log-test-") + tag + "-" +
                    std::to_string(::getpid());
  ::mkdir(dir.c_str(), 0755);
  return dir;
}

std::vector<std::string> ListLogFiles(const std::string& dir,
                                      const std::string& base) {
  std::vector<std::string> out;
  DIR* d = ::opendir(dir.c_str());
  struct dirent* item;

  while ((item = ::readdir(d)) != nullptr) {
    std::string name = item->d_name;

    if (name.rfind(base, 0) == 0) {
      out.push_back(dir + "/" + name);
    }
  }

  ::closedir(d);
  std::sort(out.begin(), out.end());
  return out;
}

std::string Slurp(const std::string& path) {
  std::ifstream f(path);
  std::stringstream ss;
  ss << f.rdbuf();
  return ss.str();
}

}  // namespace

static std::string g_captured;

TEST_CASE("LogFile appends and rolls by size") {
  std::string dir = TestDir("size");
  {
    LogFile file(dir, "app", 256);
    std::string line(100, 'x');
    line += "\n";

    for (int i = 0; i < 10; ++i) {
      file.Append(line.data(), line.size());
    }

    file.Flush();
  }

  auto files = ListLogFiles(dir, "app.");
  CHECK(files.size() >= 4);  // 1000 bytes / 256

  size_t total = 0;

  for (auto& f : files) total += Slurp(f).size();

  CHECK(total == 10u * 101);
}

TEST_CASE("LogFile roll starts a new file") {
  std::string dir = TestDir("roll");
  {
    LogFile file(dir, "r");
    file.Append("one\n", 4);
    file.Roll();
    file.Append("two\n", 4);
    file.Flush();
  }

  auto files = ListLogFiles(dir, "r.");
  REQUIRE(files.size() == 2);
  // 同秒滚动时 ".1.log" 字典序在前，按内容而非名字顺序断言
  std::string c0 = Slurp(files[0]);
  std::string c1 = Slurp(files[1]);
  CHECK(((c0 == "one\n" && c1 == "two\n") || (c0 == "two\n" && c1 == "one\n")));
}

TEST_CASE("AsyncLogging no-loss under multi-thread load") {
  std::string dir = TestDir("async");
  AsyncLogging logging(dir, "a", 1 << 16);
  logging.Start();
  CHECK(logging.Running());

  const int kThreads = 4;
  const int kPer = 2500;
  std::vector<std::thread> workers;

  for (int t = 0; t < kThreads; ++t) {
    workers.emplace_back([&logging, t]() {
      for (int i = 0; i < kPer; ++i) {
        char line[64];
        int n =
            ::snprintf(line, sizeof(line), "[INFO] thread%d line%05d\n", t, i);
        logging.Append(line, n);
      }
    });
  }

  for (auto& w : workers) w.join();

  logging.Stop();

  size_t count = 0;

  for (auto& f : ListLogFiles(dir, "a.")) {
    std::string content = Slurp(f);

    for (const char* token : {"thread0", "thread1", "thread2", "thread3"}) {
      size_t pos = 0;

      while ((pos = content.find(token, pos)) != std::string::npos) {
        ++count;
        pos += ::strlen(token);
      }
    }
  }

  CHECK(count == static_cast<size_t>(kThreads * kPer));
}

TEST_CASE("AsyncLogging daily roll registers wheel timer") {
  std::string dir = TestDir("daily");
  EventLoop loop;
  AsyncLogging logging(dir, "d");

  loop.RunInLoop([&logging, &loop]() {
    logging.EnableDailyRoll(&loop);
    loop.Quit();
  });
  loop.Loop();
}

TEST_CASE("AsyncLogging replaces and disables daily roll timer") {
  std::string dir = TestDir("daily-replace");
  EventLoop loop;
  AsyncLogging logging(dir, "d");

  loop.RunInLoop([&logging, &loop]() {
    logging.EnableDailyRoll(&loop);
    logging.EnableDailyRoll(&loop);
    logging.DisableDailyRoll();
    loop.Quit();
  });
  loop.Loop();
}

TEST_CASE("Logger threshold drops below-level lines") {
  Logger::Instance().SetSink(
      [](const char* line, int len, bool) { g_captured.assign(line, len); });
  int saved = Logger::Threshold();
  Logger::SetThreshold(kError);

  g_captured.clear();
  LOG_INFO("should be dropped %d", 1);
  CHECK(g_captured.empty());

  LOG_ERROR("should pass %d", 2);
  CHECK(g_captured.find("should pass") != std::string::npos);
  CHECK(g_captured.find("[ERROR]") != std::string::npos);

  Logger::SetThreshold(saved);
  Logger::Instance().SetSink(nullptr);
}

TEST_CASE("AsyncLogging Flush makes previous lines visible") {
  std::string dir = TestDir("flush");
  AsyncLogging logging(dir, "f", 1 << 20);
  logging.Start();

  const std::string line = "flushed-line\n";
  logging.Append(line.data(), line.size());
  logging.Flush();
  logging.Flush(true);

  std::string all;
  for (const auto& file : ListLogFiles(dir, "f.")) {
    all += Slurp(file);
  }

  CHECK(all.find("flushed-line") != std::string::npos);
  logging.Stop();
}

TEST_CASE("Logger instances have independent threshold and sink") {
  std::string captured;
  Logger logger(kError);
  logger.SetSink([&captured](const char* line, int len, bool) {
    captured.assign(line, len);
  });

  logger.Log("info-line", kInfo);
  CHECK(captured.empty());

  logger.Log("error-line", kError);
  CHECK(captured.find("error-line") != std::string::npos);
  CHECK(captured.find("[ERROR]") != std::string::npos);
}

}  // namespace mgkl
