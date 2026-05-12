#include "EpollPoller.h"
#include "Logging.h"
#include <errno.h>
#include <string.h>
#include <unistd.h>
const int kNew = -1;    // channel 不在 Poller 中
const int kAdded = 1;   // channel 已经添加到 Poller 中
const int kDeleted = 2; // channel 已经从 Poller 中删除

EpollPoller::EpollPoller(EventLoop *loop)
    : Poller(loop),
      epollfd_(::epoll_create1(EPOLL_CLOEXEC)),
      events_(kInitEventListSize)
{
    if (epollfd_ < 0)
    {
        // 创建 epoll 文件描述符失败，记录日志并终止程序
        LOG_FATAL << "epoll create error : " << strerror(errno);
    }
}
EpollPoller::~EpollPoller()
{
    ::close(epollfd_); // 关闭 epoll 文件描述符
}

Timestamp EpollPoller::poll(int timeoutMs, ChannelList *activeChannels)
{
    LOG_DEBUG << "func=" << __FUNCTION__ << " => fd total count:" << channels_.size();
    int numEvents = ::epoll_wait(epollfd_, &*events_.begin(), static_cast<int>(events_.size()), timeoutMs);
    int saveErrno = errno; // 保存 errno 的值，以便后续使用
    Timestamp nowtime(Timestamp::now());
    if (numEvents > 0)
    {
        LOG_DEBUG << numEvents << " events happened";
        fillActiveChannels(numEvents, activeChannels);
        if(static_cast<size_t>(numEvents) == events_.size())
        {
            events_.resize(events_.size() * 2); // 如果发生的事件数量等于当前事件列表的大小，说明事件列表可能不够用，扩大事件列表的大小
        }
    }
    else if (numEvents == 0)
    {
        LOG_DEBUG << "nothing happened";
    }
    else
    {
        if (saveErrno != EINTR) // 如果错误不是由信号中断引起的，记录错误日志
        {
            LOG_ERROR << "EpollPoller::poll() error : " << strerror(saveErrno);
        }
    }
    return nowtime; // 返回当前时间戳
}
void EpollPoller::updateChannel(Channel *channel)
{
    const int index = channel->index(); // 获取 channel 的状态
    LOG_INFO << "func=" << __FUNCTION__ << " => fd=" << channel->fd() << " events=" << channel->events() << " index=" << index;
    if (index == kNew || index == kDeleted)
    {
        if (index == kNew)
        {
            int fd = channel->fd();
            channels_[fd] = channel; // 将 channel 添加到 channels_ 中
        }
        // else
        // {

        // }
        channel->set_index(kAdded);     // 将 channel 的状态设置为 kAdded
        update(EPOLL_CTL_ADD, channel); // 将 channel 添加到 epoll 中
    }
    else
    {
        if (channel->isNoneEvent())
        {
            update(EPOLL_CTL_DEL, channel); // 将 channel 从 epoll 中删除
            channel->set_index(kDeleted);   // 将 channel 的状态设置为 kDeleted
        }
        else
        {
            update(EPOLL_CTL_MOD, channel); // 修改 channel 在 epoll 中的事件
        }
    }
}
void EpollPoller::removeChannel(Channel *channel)
{
    const int index = channel->index();
    LOG_INFO << "func=" << __FUNCTION__ << " => fd=" << channel->fd() << " events=" << channel->events() << " index=" << index;
    channels_.erase(channel->fd()); // 将 channel 从 channels_ 中删除
    if (index == kAdded)
    {
        update(EPOLL_CTL_DEL, channel); // 将 channel 从 epoll 中删除
    }
    channel->set_index(kNew); // 将 channel 的状态设置为 kNew
}
void EpollPoller::update(int operation, Channel *channel)
{
    epoll_event event;
    memset(&event, 0, sizeof(event));
    event.events = channel->events(); // 设置事件类型
    event.data.ptr = channel;         // 将 channel 的指针存储在 epoll_event 的 data 字段中
    int fd = channel->fd();
    if (::epoll_ctl(epollfd_, operation, fd, &event) < 0)
    {
        if (operation == EPOLL_CTL_DEL)
        {
            LOG_ERROR << "epoll_ctl del error : " << strerror(errno);
        }
        else
        {
            LOG_FATAL << "epoll_ctl add/mod error : " << strerror(errno);
        }
    }
}
void EpollPoller::fillActiveChannels(int numEvents, ChannelList *activeChannels) const
{
    for (int i = 0; i < numEvents; ++i)
    {
        auto *channel = static_cast<Channel *>(events_[i].data.ptr); // 从 epoll_event 的 data 字段中获取 channel 的指针
        channel->set_revents(events_[i].events); // 设置 channel 的实际发生的事件
        activeChannels->push_back(channel); // 将 channel 添加到 activeChannels 中
    }
}