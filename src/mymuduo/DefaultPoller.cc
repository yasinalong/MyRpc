#include "Poller.h"
#include "EpollPoller.h"
Poller* Poller::newDefaultPoller(EventLoop *loop)
{
    if(::getenv("MUDUO_USE_POLL"))
    {
        //如果环境变量 MUDUO_USE_POLL 存在，就使用 PollPoller
        //return new PollPoller(loop);
    }
    else
    {
        //默认使用 EpollPoller
        return new EpollPoller(loop);
    }
    return nullptr;
}