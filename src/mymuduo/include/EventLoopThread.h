#ifndef EVENTLOOPTHREAD_H
#define EVENTLOOPTHREAD_H
#include "EventLoop.h"
#include "nocopyable.h"
#include "Thread.h"
#include <thread>
#include <mutex>
#include <condition_variable>

class EventLoopThread : nocopyable
{
public:
    using ThreadInitCallback = std::function<void(EventLoop *)>;
    EventLoopThread(const ThreadInitCallback &cb = ThreadInitCallback(), const std::string &name = std::string());
    ~EventLoopThread();
    EventLoop *startLoop();
private:
    //新线程执行的函数
    void threadFunc();
    EventLoop *loop_;
    Thread thread_;
    //用来在创建线程时执行一些初始化操作，比如设置线程的名字，或者在 loop 创建成功后执行一些回调函数
    ThreadInitCallback callback_;

    //用来表示 loop 是否已经创建成功，loop 创建成功后会通知 startLoop() 函数
    //startLoop() 函数会等待 loop 创建成功后才返回 loop 的指针
    std::mutex mutex_;
    std::condition_variable cond_;
};

#endif // EVENTLOOPTHREAD_H