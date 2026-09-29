#include "EventLoopThreadPool.h"
EventLoopThreadPool::EventLoopThreadPool(EventLoop* baseLoop, const std::string& nameArg)
    : baseLoop_(baseLoop),
      name_(nameArg),
      started_(false),
      numThreads_(0),
      next_(0)
{
}
void EventLoopThreadPool::start(const EventLoopThread::ThreadInitCallback& cb)
{
    started_ = true;
    for (int i = 0; i < numThreads_; ++i)
    {
        /*muduo 源代码是这样写的,但是我觉得直接用 std::to_string 就好了，而且这是变长数组，性能也不太好
        char buf[nume_.size() +32];
        snprintf(buf, sizeof buf, "%s%d", name_.c_str(), i);
        */
        std::string threadName = name_ + std::to_string(i);
        std::unique_ptr<EventLoopThread> t(new EventLoopThread(cb,threadName));
        threads_.push_back(std::move(t));
        loops_.push_back(threads_[i]->startLoop());
    }
    //表示没有设置线程数量，就一个线程运行在 baseLoop_ 上
    if (numThreads_ == 0 && cb)
    {
        cb(baseLoop_);
    }
}

EventLoop* EventLoopThreadPool::getNextLoop()
{
    EventLoop* loop = baseLoop_;
    if (!loops_.empty())
    {
        loop = loops_[next_];
        ++next_;
        if (static_cast<size_t>(next_) >= loops_.size())
        {
            next_ = 0;
        }
    }
    return loop;
}

std::vector<EventLoop*> EventLoopThreadPool::getAllLoops()
{
    if (loops_.empty())
    {
        return std::vector<EventLoop*>(1, baseLoop_);
    }
    else
    {
        return loops_;
    }
}
