#ifndef EVENTLOOPTHREADPOOL_H
#define EVENTLOOPTHREADPOOL_H
#include "nocopyable.h"
#include "EventLoop.h"
#include "EventLoopThread.h"
#include <vector>
#include <memory>
#include <string>
class EventLoopThreadPool : public nocopyable
{
public:
    EventLoopThreadPool(EventLoop* baseLoop, const std::string& nameArg);
    ~EventLoopThreadPool() = default;
    void setThreadNum(int numThreads) { numThreads_ = numThreads; }
    void start(const EventLoopThread::ThreadInitCallback& cb = EventLoopThread::ThreadInitCallback());
    EventLoop* getNextLoop();
    std::vector<EventLoop*> getAllLoops();

    bool started() const { return started_; }
    const std::string& name() const { return name_; }
private:
    EventLoop* baseLoop_;
    std::string name_;
    bool started_;
    int numThreads_;
    int next_;
    std::vector<std::unique_ptr<EventLoopThread>> threads_;//创建新线程的线程对象列表
    std::vector<EventLoop*> loops_;
};

#endif // EVENTLOOPTHREADPOOL_H