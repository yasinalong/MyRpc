#ifndef EVENTLOOPTHREAD_H
#define EVENTLOOPTHREAD_H
#include "EventLoop.h"
#include "nocopyable.h"
#include "Thread.h"
#include <thread>
#include <mutex>
#include <condition_variable>
#include <exception>
#include <memory>

class EventLoopThread : nocopyable
{
public:
    using ThreadInitCallback = std::function<void(EventLoop *)>;
    EventLoopThread(const ThreadInitCallback &cb = ThreadInitCallback(), const std::string &name = std::string());
    ~EventLoopThread();
    EventLoop *startLoop();
private:
    struct State {
        State() : loop(nullptr) {}
        EventLoop *loop;
        std::exception_ptr initialization_error;
        std::mutex mutex;
        std::condition_variable condition;
    };

    static void threadFunc(const std::shared_ptr<State> &state,
                           const ThreadInitCallback &callback);
    std::shared_ptr<State> state_;
    Thread thread_;
};

#endif // EVENTLOOPTHREAD_H
