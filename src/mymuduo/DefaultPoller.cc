#include "Poller.h"
#include "EpollPoller.h"
#include "Log/Logging.h"

Poller* Poller::newDefaultPoller(EventLoop *loop)
{
    if(::getenv("MUDUO_USE_POLL"))
    {
        // PollPoller 尚未实现，不能因为一个环境变量返回空指针。
        LOG_WARN << "MUDUO_USE_POLL is not supported; falling back to epoll";
    }
    return new EpollPoller(loop);
}
