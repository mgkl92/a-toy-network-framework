#include "mgkl/reactor/time_wheel.h"

#include <assert.h>

#include <algorithm>

namespace mgkl {

namespace {

int64_t TicksForDelay(int64_t delay_us) {
  if (delay_us <= 0) {
    return 1;
  }
  return std::max<int64_t>(1, (delay_us - 1) / TimeWheel::kTickUs + 1);
}

}  // namespace

TimeWheel::TimerId TimeWheel::Schedule(int64_t delay_us, Callback cb,
                                       NextDelay next_delay) {
  auto entry = std::make_unique<Entry>();
  entry->id = next_id_++;
  entry->cb = std::move(cb);
  entry->next_delay = std::move(next_delay);

  entry->expire_tick = current_tick_ + TicksForDelay(delay_us);

  Entry* raw = entry.get();
  entries_.emplace(raw->id, std::move(entry));
  InsertEntry(raw);

  return raw->id;
}

void TimeWheel::PlaceInto(Entry* entry, int& level, int& slot) {
  int64_t delta = entry->expire_tick - current_tick_;

  if (delta < kSlots) {
    level = 0;
    slot = static_cast<int>(entry->expire_tick & (kSlots - 1));
    return;
  }

  for (int l = 1; l < kLevels; ++l) {
    if (delta < (static_cast<int64_t>(1) << (6 * (l + 1)))) {
      level = l;
      slot = static_cast<int>((entry->expire_tick >> (6 * l)) & (kSlots - 1));
      return;
    }
  }

  level = kLevels;  // 溢出
  slot = -1;
}

void TimeWheel::InsertEntry(Entry* entry) {
  int level = 0;
  int slot = 0;
  PlaceInto(entry, level, slot);

  if (level == kLevels) {
    overflow_.push_back(entry);
  } else {
    buckets_[level][slot].push_back(entry);
  }
}

void TimeWheel::Cancel(TimerId id) {
  auto it = entries_.find(id);

  if (it != entries_.end()) {
    it->second->cancelled = true;
  }
}

void TimeWheel::AdvanceOneTick() {
  ++current_tick_;

  // 顺序必须是：溢出回收 -> 自高向低级联 -> L0 触发。
  // 若先扫 L0，expireTick % 64 == 0 的任务会级联进"本 tick 刚扫完的槽"，
  // 晚 64 格（一整圈）才触发；L2 先于 L1 级联，使跨级搬运能在同一 tick 内接力。

  // 溢出回收：每个完整跨度周期把进入跨度的任务搬回轮内
  if (current_tick_ % kSpanTicks == 0 && !overflow_.empty()) {
    std::vector<Entry*> remaining;

    for (Entry* e : overflow_) {
      if (e->expire_tick - current_tick_ < kSpanTicks) {
        InsertEntry(e);
      } else {
        remaining.push_back(e);
      }
    }

    overflow_.swap(remaining);
  }

  for (int l = kLevels - 1; l >= 1; --l) {
    const int64_t rollover = static_cast<int64_t>(1) << (6 * l);

    if (current_tick_ % rollover == 0) {
      std::list<Entry*> moving;
      moving.swap(buckets_[l][(current_tick_ >> (6 * l)) & (kSlots - 1)]);

      for (Entry* e : moving) {
        InsertEntry(e);
      }
    }
  }

  // 0 级：到期检查
  std::list<Entry*> firing;
  firing.swap(buckets_[0][current_tick_ & (kSlots - 1)]);

  for (Entry* e : firing) {
    // 不变式：能进入当前槽的 entry 都已到期（schedule/重排只产生未来
    // expireTick，级联在同 tick 的 L0 扫描前完成）
    assert(e->expire_tick <= current_tick_ &&
           "TimeWheel: bucket entry not yet due");
    HandleExpired(e);
  }
}

void TimeWheel::HandleExpired(Entry* e) {
  if (e->cancelled) {
    entries_.erase(e->id);
    return;
  }

  const bool repeating = static_cast<bool>(e->next_delay);

  if (repeating) {
    // 重复任务保留 id：回调中 cancel(id) 可终止后续
    e->cb();

    if (e->cancelled) {
      entries_.erase(e->id);
      return;
    }

    int64_t delay = std::max<int64_t>(0, e->next_delay());
    e->expire_tick = current_tick_ + TicksForDelay(delay);
    InsertEntry(e);
  } else {
    Callback cb = std::move(e->cb);
    entries_.erase(
        e->id);  // entry 析构（bucket 中的悬垂指针已在本轮 swap 出清）
    cb();
  }
}

}  // namespace mgkl
