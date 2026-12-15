#include "EPollPoller.hpp"
#include "Channel.hpp"
#include "Logger.hpp"

#include <errno.h>
#include <assert.h>
#include <sys/epoll.h>
#include <unistd.h>
#include <string.h>

namespace mgkl {

// 与 Channel 中 index_ 成员变量相关，表示 Channel 与 Poller 之间的状态
// Channel 尚未添加到 Poller（或已从 channels_ 中移除）
static const int kNew = -1;

// Channel 已经添加到 Poller
static const int kAdded = 1;

EPollPoller::EPollPoller(EventLoop * loop):
    Poller(loop), epollfd_(::epoll_create1(EPOLL_CLOEXEC)), events_(kInitEventListSize) {
    if (epollfd_ < 0) {
        LOG_FATAL("epoll_create error:%d \n", errno);
    }
}

EPollPoller::~EPollPoller() {
    ::close(epollfd_);
}

Timestamp EPollPoller::poll(int timeoutMs, ChannelList * activeChannels) {
    LOG_INFO("func=%s => fd total count:%lu\n", __FUNCTION__, channels_.size());

    int numEvents = ::epoll_wait(epollfd_, &(*events_.begin()), static_cast<int>(events_.size()), timeoutMs);
    int saveErrno = errno;

    Timestamp now(Timestamp::now());

    if (numEvents > 0) {
        LOG_INFO("%d events happend\n", numEvents);
        fillActiveChannels(numEvents, activeChannels);

        // 由 Poller 监听的所有事件均发生！
        if (numEvents == static_cast<int>(events_.size())) {
            // 扩容
            events_.resize(events_.size() * 2);
        }
    } else if (numEvents == 0) {
        // 超时
        LOG_DEBUG("%s timeout!\n", __FUNCTION__);
    } else {
        // 检查错误码是否为外部中断
        if (saveErrno != EINTR) {
            errno = saveErrno;
            LOG_ERROR("EPollPoller::poll() error!");
        }
    }

    return now;
}

// updateChannel 维护 channels_ 与 epoll 注册状态的一致性：
// 当 Channel 不再关注任何事件时，执行 EPOLL_CTL_DEL 并从 channels_ 中擦除，
// 避免 map 中长期残留指向已析构对象的悬垂 Channel*
void EPollPoller::updateChannel(Channel * channel) {
    const int index = channel->index();

    LOG_INFO("func=%s => fd=%d events=%d index=%d\n", __FUNCTION__, channel->fd(), channel->events(), index);

    if (index == kNew) {
        int fd = channel->fd();
        channels_[fd] = channel;

        channel->set_index(kAdded);
        update(EPOLL_CTL_ADD, channel);
    } else {
        assert(index == kAdded);
        int fd = channel->fd();
        // 当前 Channel 无感兴趣事件
        if (channel->isNoneEvent()) {
            update(EPOLL_CTL_DEL, channel);
            channels_.erase(fd);
            channel->set_index(kNew);
        } else {
            // 更新感兴趣事件集合
            update(EPOLL_CTL_MOD, channel);
        }
    }
}

void EPollPoller::removeChannel(Channel * channel) {
    int fd = channel->fd();
    channels_.erase(fd);

    LOG_INFO("func=%s => fd=%d\n", __FUNCTION__, fd);

    int index = channel->index();
    // 如果当前 channel 处于被监听状态，则将其删除
    if (index == kAdded) {
        update(EPOLL_CTL_DEL, channel);
    }

    channel->set_index(kNew);
}

void EPollPoller::fillActiveChannels(int numEvents, ChannelList * activeChannels) const {
    for (int i = 0; i < numEvents; ++i) {
        Channel * channel = static_cast<Channel *>(events_[i].data.ptr);
        channel->set_revents(events_[i].events);
        activeChannels->push_back(channel);
    }
}

void EPollPoller::update(int operation, Channel * channel) {
    epoll_event event;

    ::memset(&event, 0, sizeof(event));

    int fd = channel->fd();

    event.events = channel->events();
    // event.data.fd = fd;
    event.data.ptr = channel;

    if (::epoll_ctl(epollfd_, operation, fd, &event) < 0) {
        if (operation == EPOLL_CTL_DEL) {
            LOG_ERROR("epoll_ctl del error:%d\n", errno);
        } else if (operation == EPOLL_CTL_ADD) {
            // 注册失败不应终结进程：回滚 poller 侧状态；
            // Channel 对象保持 kNew，后续 update 会重试（无返回值可传播，尽力而为）
            LOG_ERROR("epoll_ctl add error:%d fd:%d\n", errno, fd);
            channels_.erase(fd);
            channel->set_index(kNew);
        } else {
            LOG_ERROR("epoll_ctl mod error:%d fd:%d\n", errno, fd);
        }
    }
}

}  // namespace mgkl
