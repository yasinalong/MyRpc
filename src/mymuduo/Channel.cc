#include "Channel.h"
#include <sys/epoll.h>
const int Channel::kNoneEvent = 0;
const int Channel::kReadEvent = EPOLLIN | EPOLLPRI;
const int Channel::kWriteEvent = EPOLLOUT;

Channel::Channel(EventLoop *loop, int fd)
    : loop_(loop), fd_(fd), events_(0), revents_(0), index_(-1), tied_(false) {}
Channel::~Channel()
{
}
void Channel::tie(const std::shared_ptr<void> &obj)
{
    tie_ = obj;
    tied_ = true;
}
void Channel::update()
{
    // 调用 EventLoop 的 updateChannel() 方法，EventLoop 会调用 Poller 的 updateChannel() 方法
    // Poller 的 updateChannel() 方法会根据 channel 的状态来决定是添加、修改还是删除 channel
    loop_->updateChannel(this);
}
void Channel::remove()
{
    // 调用 EventLoop 的 removeChannel() 方法，EventLoop 会调用 Poller 的 removeChannel() 方法
    // Poller 的 removeChannel() 方法会根据 channel 的状态来删除 channel
    loop_->removeChannel(this);
}
void Channel::handleEvent(Timestamp receiveTime)
{
    // 先判断 channel 是否被 tie 住了，如果被 tie 住了，就获取 tie_ 的 shared_ptr，如果获取成功，就说明 tie_ 还存在，就可以安全地执行回调函数了
    if (tied_)
    {
        std::shared_ptr<void> guard = tie_.lock();
        if (guard)
        {
            handleEventWithGuard(receiveTime);
        }
    }
    else
    {
        handleEventWithGuard(receiveTime);
    }
}
void Channel::handleEventWithGuard(Timestamp receiveTime)
{
    // A callback may remove and destroy the Channel (Connector does this when
    // a nonblocking connect completes). Snapshot every value first so event
    // dispatch never dereferences `this` after invoking the first callback.
    const int returned_events = revents_;
    const EventCallback close_callback = closeCallback_;
    const EventCallback error_callback = errorCallback_;
    const ReadEventCallback read_callback = readCallback_;
    const EventCallback write_callback = writeCallback_;

    if ((returned_events & EPOLLHUP) && !(returned_events & EPOLLIN))
    {
        // EPOLLHUP 事件表示对端关闭了连接，如果没有 EPOLLIN 事件
        //说明没有数据可读了，就可以认为连接已经关闭了，就可以执行 closeCallback_ 回调函数了
        if (close_callback)
        {
            close_callback();
        }
    }
    if (returned_events & EPOLLERR)
    {
        // EPOLLERR 事件表示发生了错误，可以执行 errorCallback_ 回调函数
        if (error_callback)
        {
            error_callback();
        }
    }
    if (returned_events & (EPOLLIN | EPOLLPRI | EPOLLRDHUP))
    {
        //可读事件
        if (read_callback)
        {
            read_callback(receiveTime);
        }
    }
    if (returned_events & EPOLLOUT)
    {
        //可写事件
        if (write_callback)
        {
            write_callback();
        }
    }
}
