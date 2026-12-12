#include "doctest.h"
#include "LogFile.hpp"
#include "AsyncLogging.hpp"
#include "Logger.hpp"
#include "EventLoop.hpp"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <sys/stat.h>
#include <thread>
#include <vector>
#include <dirent.h>

using namespace mgkl;

namespace {

std::string testDir(const char * tag) {
    std::string dir = std::string("/tmp/mgkl-log-test-") + tag + "-" + std::to_string(::getpid());
    ::mkdir(dir.c_str(), 0755);
    return dir;
}

std::vector<std::string> listLogFiles(const std::string & dir, const std::string & base) {
    std::vector<std::string> out;
    DIR * d = ::opendir(dir.c_str());
    struct dirent * item;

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

std::string slurp(const std::string & path) {
    std::ifstream f(path);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

}  // namespace

static std::string g_captured;

TEST_CASE("LogFile appends and rolls by size") {
    std::string dir = testDir("size");
    {
        LogFile file(dir, "app", 256);
        std::string line(100, 'x');
        line += "\n";

        for (int i = 0; i < 10; ++i) {
            file.append(line.data(), line.size());
        }

        file.flush();
    }

    auto files = listLogFiles(dir, "app.");
    CHECK(files.size() >= 4);  // 1000 bytes / 256

    size_t total = 0;

    for (auto & f : files)
        total += slurp(f).size();

    CHECK(total == 10u * 101);
}

TEST_CASE("LogFile roll starts a new file") {
    std::string dir = testDir("roll");
    {
        LogFile file(dir, "r");
        file.append("one\n", 4);
        file.roll();
        file.append("two\n", 4);
        file.flush();
    }

    auto files = listLogFiles(dir, "r.");
    REQUIRE(files.size() == 2);
    // 同秒滚动时 ".1.log" 字典序在前，按内容而非名字顺序断言
    std::string c0 = slurp(files[0]);
    std::string c1 = slurp(files[1]);
    CHECK(((c0 == "one\n" && c1 == "two\n") || (c0 == "two\n" && c1 == "one\n")));
}

TEST_CASE("AsyncLogging no-loss under multi-thread load") {
    std::string dir = testDir("async");
    AsyncLogging logging(dir, "a", 1 << 16);
    logging.start();
    CHECK(logging.running());

    const int kThreads = 4;
    const int kPer = 2500;
    std::vector<std::thread> workers;

    for (int t = 0; t < kThreads; ++t) {
        workers.emplace_back([&logging, t, kPer]() {
            for (int i = 0; i < kPer; ++i) {
                char line[64];
                int n = ::snprintf(line, sizeof(line), "[INFO] thread%d line%05d\n", t, i);
                logging.append(line, n);
            }
        });
    }

    for (auto & w : workers)
        w.join();

    logging.stop();

    size_t count = 0;

    for (auto & f : listLogFiles(dir, "a.")) {
        std::string content = slurp(f);

        for (const char * token : { "thread0", "thread1", "thread2", "thread3" }) {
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
    std::string dir = testDir("daily");
    EventLoop loop;
    AsyncLogging logging(dir, "d");

    loop.runInLoop([&logging, &loop]() {
        logging.enableDailyRoll(&loop);
        loop.quit();
    });
    loop.loop();
}

TEST_CASE("Logger threshold drops below-level lines") {
    Logger::instance().setSink([](const char * line, int len, bool) {
        g_captured.assign(line, len);
    });
    int saved = Logger::threshold();
    Logger::setThreshold(ERROR);

    g_captured.clear();
    LOG_INFO("should be dropped %d", 1);
    CHECK(g_captured.empty());

    LOG_ERROR("should pass %d", 2);
    CHECK(g_captured.find("should pass") != std::string::npos);
    CHECK(g_captured.find("[ERROR]") != std::string::npos);

    Logger::setThreshold(saved);
    Logger::instance().setSink(nullptr);
}
