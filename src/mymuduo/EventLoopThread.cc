#include "EventLoopThread.h"

EventLoopThread::EventLoopThread(const ThreadInitCallback &cb, const std::string &name)
    : loop_(nullptr),
      thread_(std::bind(&EventLoopThread::threadFunc, this), name),
      callback_(cb),
      mutex_(),
      cond_()
{
}
EventLoopThread::~EventLoopThread()
{
    if (loop_ != nullptr)
    {
        loop_->quit();
        thread_.join();
    }
}

EventLoop *EventLoopThread::startLoop()
{
    thread_.start();

    {
        std::unique_lock<std::mutex> lock(mutex_);
        while (loop_ == nullptr)
        {
            cond_.wait(lock);
        }
    }
    return loop_;
}
void EventLoopThread::threadFunc()
{
    //loop 栈上空间内存自动释放
    EventLoop loop;

    if (callback_)//threadInitCallback()
    {
        callback_(&loop);
    }

    {
        std::lock_guard<std::mutex> lock(mutex_);
        loop_ = &loop;
        cond_.notify_one();
    }

    loop.loop();
    std::lock_guard<std::mutex> lock(mutex_);
    loop_ = nullptr;
    
}