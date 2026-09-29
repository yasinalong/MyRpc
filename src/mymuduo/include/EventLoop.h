#ifndef EVENTLOOP_H
#define EVENTLOOP_H
#include <atomic>
#include <vector>
#include <memory>
#include <functional>
#include <mutex>
#include <chrono>
#include "CurrentThread.h"
#include "Timestamp.h"
#include "TimerId.h"
#include "nocopyable.h"
#include "Poller.h"

class Channel;
class Poller;
class TimerQueue;
class EventLoop : public nocopyable
{
public:
    using Functor = std::function<void()>;
    using ChannelList = std::vector<Channel *>;

    EventLoop();
    ~EventLoop();

    // 事件循环，负责监听事件并分发事件给对应的 channel 处理
    void loop();
    void quit();

    // 返回 poll 返回的时间
    Timestamp pollReturnTime() const { return pollReturnTime_; }

    // 在 EventLoop 所在线程中执行 cb
    void runInLoop(Functor cb);
    // 把 cb 放入队列，唤醒 EventLoop 所在线程执行 cb
    void queueInLoop(Functor cb);

    TimerId runAt(std::chrono::steady_clock::time_point when, Functor cb);
    TimerId runAfter(std::chrono::milliseconds delay, Functor cb);
    TimerId runEvery(std::chrono::milliseconds interval, Functor cb);
    void cancel(TimerId timer_id);

    void wakeup();
    void updateChannel(Channel *channel);
    void removeChannel(Channel *channel);
    bool hasChannel(Channel *channel);

    // 判断当前线程是否是创建 EventLoop 的线程
    bool isInLoopThread() const { return threadId_ == CurrentThread::tid(); }

private:
    //执行增加新的连接到 Poller
    void doPendingFunctors();

    Timestamp pollReturnTime_; // poll 返回的时间

    bool looping_;                   // 是否正在事件循环
    std::atomic_bool quit_;          // 是否退出事件循环
    const pid_t threadId_;           // 线程 id
    std::unique_ptr<Poller> poller_; // 事件分发器
    std::unique_ptr<TimerQueue> timerQueue_;
    ChannelList activeChannels_;     // 活跃的 channel 列表

    int wakeupFd_;                           // 用于唤醒事件循环的文件描述符
    std::unique_ptr<Channel> wakeupChannel_; // 用于监听 wakeupFd 的 channel
    void handleRead();                       // wakeupChannel 的读回调函数

    ChannelList callingChannels_;   // 正在调用回调函数的 channel 列表
    Channel *currentActiveChannel_; // 当前正在处理的 channel

    std::mutex mutex_;                        // 保护 pendingFunctors_ 的互斥锁
    std::vector<Functor> pendingFunctors_;    // 待执行的回调函数列表
    std::atomic_bool callingPendingFunctors_; // 是否正在执行回调函数
};

#endif // EVENTLOOP_H
