#include "TimeWheel.hpp"

#include <algorithm>
#include <assert.h>

namespace mgkl {

TimeWheel::TimerId TimeWheel::schedule(int64_t delayUs, Callback cb, NextDelay nextDelay) {
    auto entry = std::make_unique<Entry>();
    entry->id = nextId_++;
    entry->cb = std::move(cb);
    entry->nextDelay = std::move(nextDelay);

    int64_t ticks = delayUs > 0 ? delayUs / kTickUs : 0;
    entry->expireTick = currentTick_ + std::max<int64_t>(1, ticks);

    Entry * raw = entry.get();
    entries_.emplace(raw->id, std::move(entry));
    insertEntry(raw);

    return raw->id;
}

void TimeWheel::placeInto(Entry * entry, int & level, int & slot) {
    int64_t delta = entry->expireTick - currentTick_;

    if (delta < kSlots) {
        level = 0;
        slot = static_cast<int>(entry->expireTick & (kSlots - 1));
        return;
    }

    for (int l = 1; l < kLevels; ++l) {
        if (delta < (static_cast<int64_t>(1) << (6 * (l + 1)))) {
            level = l;
            slot = static_cast<int>((entry->expireTick >> (6 * l)) & (kSlots - 1));
            return;
        }
    }

    level = kLevels;  // 溢出
    slot = -1;
}

void TimeWheel::insertEntry(Entry * entry) {
    int level = 0;
    int slot = 0;
    placeInto(entry, level, slot);

    if (level == kLevels) {
        overflow_.push_back(entry);
    } else {
        buckets_[level][slot].push_back(entry);
    }
}

void TimeWheel::cancel(TimerId id) {
    auto it = entries_.find(id);

    if (it != entries_.end()) {
        it->second->cancelled = true;
    }
}

void TimeWheel::advanceOneTick() {
    ++currentTick_;

    // 顺序必须是：溢出回收 -> 自高向低级联 -> L0 触发。
    // 若先扫 L0，expireTick % 64 == 0 的任务会级联进"本 tick 刚扫完的槽"，
    // 晚 64 格（一整圈）才触发；L2 先于 L1 级联，使跨级搬运能在同一 tick 内接力。

    // 溢出回收：每个完整跨度周期把进入跨度的任务搬回轮内
    if (currentTick_ % kSpanTicks == 0 && !overflow_.empty()) {
        std::vector<Entry *> remaining;

        for (Entry * e : overflow_) {
            if (e->expireTick - currentTick_ < kSpanTicks) {
                insertEntry(e);
            } else {
                remaining.push_back(e);
            }
        }

        overflow_.swap(remaining);
    }

    for (int l = kLevels - 1; l >= 1; --l) {
        const int64_t rollover = static_cast<int64_t>(1) << (6 * l);

        if (currentTick_ % rollover == 0) {
            std::list<Entry *> moving;
            moving.swap(buckets_[l][(currentTick_ >> (6 * l)) & (kSlots - 1)]);

            for (Entry * e : moving) {
                insertEntry(e);
            }
        }
    }

    // 0 级：到期检查
    std::list<Entry *> firing;
    firing.swap(buckets_[0][currentTick_ & (kSlots - 1)]);

    for (Entry * e : firing) {
        // 不变式：能进入当前槽的 entry 都已到期（schedule/重排只产生未来
        // expireTick，级联在同 tick 的 L0 扫描前完成）
        assert(e->expireTick <= currentTick_ && "TimeWheel: bucket entry not yet due");
        handleExpired(e);
    }
}

void TimeWheel::handleExpired(Entry * e) {
    if (e->cancelled) {
        entries_.erase(e->id);
        return;
    }

    const bool repeating = static_cast<bool>(e->nextDelay);

    if (repeating) {
        // 重复任务保留 id：回调中 cancel(id) 可终止后续
        e->cb();

        if (e->cancelled) {
            entries_.erase(e->id);
            return;
        }

        int64_t delay = std::max<int64_t>(0, e->nextDelay());
        int64_t ticks = std::max<int64_t>(1, delay / kTickUs);
        e->expireTick = currentTick_ + ticks;
        insertEntry(e);
    } else {
        Callback cb = std::move(e->cb);
        entries_.erase(e->id);  // entry 析构（bucket 中的悬垂指针已在本轮 swap 出清）
        cb();
    }
}

}  // namespace mgkl
