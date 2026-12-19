#include "mgkl/log/async_logging.h"

#include <assert.h>

#include <algorithm>
#include <chrono>

#include "mgkl/log/logger.h"
#include "mgkl/reactor/event_loop.h"

namespace mgkl {

AsyncLogging::AsyncLogging(const std::string& dir, const std::string& basename,
                           int64_t max_bytes, size_t max_pending_buffers)
    : file_(std::make_shared<LogFile>(dir, basename, max_bytes)),
      max_pending_buffers_(std::max<size_t>(1, max_pending_buffers)),
      running_(false),
      stopped_(true) {
  spare_buffers_.reserve(kInitialSpares);

  for (int i = 0; i < kInitialSpares; ++i) {
    std::string buf;
    buf.reserve(kLargeBufferBytes);
    spare_buffers_.push_back(std::move(buf));
  }
}

AsyncLogging::~AsyncLogging() {
  if (running_) {
    Stop();
  }
  DisableDailyRoll();
}

void AsyncLogging::Start() {
  assert(!started_ && "AsyncLogging::start must be called once");
  started_ = true;
  running_ = true;

  {
    std::lock_guard<std::mutex> lock(mutex_);
    stopped_ = false;
  }

  thread_ = std::thread(&AsyncLogging::ThreadFunc, this);
}

void AsyncLogging::Stop() {
  running_ = false;
  cond_full_.notify_all();

  if (thread_.joinable()) {
    thread_.join();
  }

  // 后端 tail 已全部落盘：唤醒 stop 期间到达的直写者，让它们排在其后
  {
    std::lock_guard<std::mutex> lock(mutex_);
    stopped_ = true;
    flushed_generation_ = flush_generation_;
    flush_requested_ = false;
    flush_sync_ = false;
  }

  cond_stopped_.notify_all();
  cond_flushed_.notify_all();
}

void AsyncLogging::Flush(bool sync) {
  std::unique_lock<std::mutex> lock(mutex_);

  if (!running_) {
    lock.unlock();
    file_->Flush(sync);
    return;
  }

  if (!cur_buffer_.empty()) {
    done_buffers_.push_back(std::move(cur_buffer_));

    if (!spare_buffers_.empty()) {
      cur_buffer_ = std::move(spare_buffers_.back());
      spare_buffers_.pop_back();
    } else {
      cur_buffer_.clear();
    }

    cur_buffer_.reserve(kFrontBufferBytes);
  }

  const uint64_t target = ++flush_generation_;
  flush_requested_ = true;
  flush_sync_ = flush_sync_ || sync;
  cond_full_.notify_all();
  cond_flushed_.wait(
      lock, [this, target]() { return flushed_generation_ >= target; });
}

void AsyncLogging::Append(const char* line, size_t len) {
  {
    std::unique_lock<std::mutex> lock(mutex_);

    if (!running_) {
      // stop 进行中：等 tail 冲完再直写，避免越过已缓冲日志造成重排
      cond_stopped_.wait(lock, [this]() { return stopped_; });
      lock.unlock();
      file_->Append(line, len);
      return;
    }

    cur_buffer_.append(line, len);

    if (cur_buffer_.size() >= kLargeBufferBytes) {
      if (done_buffers_.size() >= max_pending_buffers_) {
        dropped_bytes_.fetch_add(cur_buffer_.size());
        cur_buffer_.clear();
        cur_buffer_.reserve(kFrontBufferBytes);
        return;
      }

      done_buffers_.push_back(std::move(cur_buffer_));

      if (!spare_buffers_.empty()) {
        cur_buffer_ = std::move(spare_buffers_.back());
        spare_buffers_.pop_back();
      } else {
        cur_buffer_.clear();
      }

      cur_buffer_.reserve(kFrontBufferBytes);
      cond_full_.notify_one();
    }
  }
}

void AsyncLogging::EnableDailyRoll(EventLoop* loop) {
  loop->AssertInLoopThread();
  assert(roll_loop_ == nullptr || roll_loop_ == loop);

  if (roll_timer_id_ != 0) {
    roll_loop_->Cancel(roll_timer_id_);
  }

  roll_loop_ = loop;
  std::shared_ptr<LogFile> file = file_;
  roll_timer_id_ = loop->RunDailyAt(0, 0, 0, [file]() { file->Roll(); });
}

void AsyncLogging::DisableDailyRoll() {
  if (roll_loop_ == nullptr) {
    return;
  }

  roll_loop_->AssertInLoopThread();

  if (roll_timer_id_ != 0) {
    roll_loop_->Cancel(roll_timer_id_);
    roll_timer_id_ = 0;
  }

  roll_loop_ = nullptr;
}

void AsyncLogging::ThreadFunc() {
  while (running_) {
    std::vector<std::string> batch;
    {
      std::unique_lock<std::mutex> lock(mutex_);
      // 3s 超时兜底冲刷，保证延迟上界
      cond_full_.wait_for(lock, std::chrono::seconds(3), [this]() {
        return !running_ || !done_buffers_.empty() || flush_requested_;
      });
      batch.swap(done_buffers_);
    }

    for (const std::string& buf : batch) {
      file_->Append(buf.data(), buf.size());
    }

    if (!batch.empty()) {
      file_->Flush();
    }

    {
      std::unique_lock<std::mutex> lock(mutex_);

      if (flush_requested_) {
        if (batch.empty() || flush_sync_) {
          file_->Flush(flush_sync_);
        }
        flushed_generation_ = flush_generation_;
        flush_requested_ = false;
        flush_sync_ = false;
        cond_flushed_.notify_all();
      }

      for (std::string& buf : batch) {
        buf.clear();
        buf.reserve(kLargeBufferBytes);
        spare_buffers_.push_back(std::move(buf));
      }
    }
  }

  // 收尾：把剩余全部写出
  std::vector<std::string> tail;
  {
    std::unique_lock<std::mutex> lock(mutex_);
    tail.swap(done_buffers_);

    if (!cur_buffer_.empty()) {
      tail.push_back(std::move(cur_buffer_));
      cur_buffer_ = std::string();
    }
  }

  for (const std::string& buf : tail) {
    file_->Append(buf.data(), buf.size());
  }

  file_->Flush();
}

}  // namespace mgkl
