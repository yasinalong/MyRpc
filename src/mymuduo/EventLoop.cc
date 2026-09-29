#include "EventLoop.h"
#include "EpollPoller.h"
#include "Logging.h"
#include "TimerQueue.h"
#include <exception>
#include <sys/eventfd.h>
#include <unistd.h>
#include <string.h>
__thread EventLoop *t_loopInThisThread = nullptr; // 线程局部变量，指向当前线程的 EventLoop 实例
const int kPollTimeMs = 10000; // poll 的超时时间，单位毫秒
int createEventfd()
{
    int evtfd = ::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC); // 创建一个 eventfd 文件描述符，初始值为 0，非阻塞，关闭时自动关闭
    if (evtfd < 0)
    {
        LOG_FATAL << "Failed in eventfd" << strerror(errno); // 创建 eventfd 失败，记录日志并终止程序
    }
    return evtfd;
}
EventLoop::EventLoop()
    : looping_(false),
      quit_(false),
      threadId_(CurrentThread::tid()),
      poller_(Poller::newDefaultPoller(this)),
      timerQueue_(new TimerQueue(this)),
      wakeupFd_(createEventfd()),
      wakeupChannel_(new Channel(this, wakeupFd_)),
      currentActiveChannel_(nullptr),
      callingPendingFunctors_(false)
{
    LOG_DEBUG << "EventLoop created " << this << " in thread " << threadId_;
    if (t_loopInThisThread)
    {
        LOG_FATAL << "Another EventLoop " << t_loopInThisThread << " exists in this thread " << threadId_; // 已经存在一个 EventLoop 实例，记录日志并终止程序
    }
    else
    {
        t_loopInThisThread = this; // 将当前 EventLoop 实例赋值给线程局部变量
    }
    wakeupChannel_->setReadCallback(std::bind(&EventLoop::handleRead, this)); // 设置 wakeupChannel 的读回调函数
    wakeupChannel_->enableReading(); // 启用 wakeupChannel 的读事件
}   


EventLoop::~EventLoop()
{
    LOG_DEBUG << "EventLoop " << this << " of thread " << threadId_ << " destructed";
    wakeupChannel_->disableAll(); // 禁用 wakeupChannel 的所有事件
    wakeupChannel_->remove(); // 从 poller 中移除 wakeupChannel
    ::close(wakeupFd_); // 关闭 wakeupFd 文件描述符
    t_loopInThisThread = nullptr; // 将线程局部变量置空
}

void EventLoop::handleRead()
{
    uint64_t one = 1;
    ssize_t n = ::read(wakeupFd_, &one, sizeof one); // 从 wakeupFd 中读取数据，清除事件
    if (n != sizeof one)
    {
        LOG_ERROR << "EventLoop::handleRead() reads " << n << " bytes instead of 8";
    }
}

void EventLoop::loop()
{
    looping_ = true;
    quit_ = false;
    LOG_INFO << "EventLoop " << this << " start looping";
    while(!quit_)
    {
        // EventLoopThread publishes the loop pointer immediately before
        // entering loop(). A caller can therefore queue work during this
        // small startup window. Drain it before the first blocking poll so
        // startup never depends on an already-written wakeup fd being
        // observed by epoll.
        doPendingFunctors();
        if (quit_) break;
        activeChannels_.clear(); // 清空活跃的 channel 列表
        pollReturnTime_ = poller_->poll(kPollTimeMs, &activeChannels_); // 调用 poller 的 poll 方法，获取活跃的 channel 列表
        for (Channel *channel : activeChannels_)
        {
            currentActiveChannel_ = channel; // 设置当前正在处理的 channel
            try
            {
                currentActiveChannel_->handleEvent(pollReturnTime_); // 处理事件
            }
            catch (const std::exception &exception)
            {
                LOG_ERROR << "EventLoop channel callback exception: "
                          << exception.what();
            }
            catch (...)
            {
                LOG_ERROR << "EventLoop channel callback exception: unknown";
            }
        }
        currentActiveChannel_ = nullptr; // 处理完事件后，重置当前正在处理的 channel
        doPendingFunctors(); // 执行事件处理期间新加入的回调函数
    }
    LOG_INFO << "EventLoop " << this << " stop looping";
    looping_ = false;
}
void EventLoop::quit()
{
    quit_ = true; // 设置退出标志
    if (!isInLoopThread()) // 如果不是在创建 EventLoop 的线程中调用 quit，需要唤醒事件循环
    {
        wakeup(); // 唤醒事件循环，确保能够及时退出
    }
}
void EventLoop::wakeup()
{
    uint64_t one = 1;
    ssize_t n = ::write(wakeupFd_, &one, sizeof one); // 向 wakeupFd 中写入数据，触发事件
    if (n != sizeof one)
    {
        LOG_ERROR << "EventLoop::wakeup() writes " << n << " bytes instead of 8";
    }
}

void EventLoop::doPendingFunctors()
{
    std::vector<Functor> functors; // 创建一个临时的 functors 列表
    callingPendingFunctors_ = true; // 设置正在执行回调函数的标志
    {
        std::lock_guard<std::mutex> lock(mutex_); // 加锁，保护 pendingFunctors_ 的访问
        functors.swap(pendingFunctors_); // 将 pendingFunctors_ 中的回调函数交换到临时列表中，减少锁的持有时间
    }
    for (const Functor &functor : functors)
    {
        try
        {
            if (functor) functor(); // 执行回调函数
        }
        catch (const std::exception &exception)
        {
            LOG_ERROR << "EventLoop pending callback exception: "
                      << exception.what();
        }
        catch (...)
        {
            LOG_ERROR << "EventLoop pending callback exception: unknown";
        }
    }
    callingPendingFunctors_ = false; // 执行完回调函数后，重置标志
}

void EventLoop::runInLoop(Functor cb)
{
    if (isInLoopThread()) // 如果在创建 EventLoop 的线程中调用 runInLoop，直接执行回调函数
    {
        cb();
    }
    else // 否则，将回调函数加入待处理的回调函数列表，并唤醒事件循环
    {
        queueInLoop(std::move(cb)); // 将回调函数加入待处理的回调函数列表
        wakeup(); // 唤醒事件循环，确保能够及时执行回调函数
    }
}
void EventLoop::queueInLoop(Functor cb)
{
    {
        std::lock_guard<std::mutex> lock(mutex_); // 加锁，保护 pendingFunctors_ 的访问
        //pendingFunctors_.push_back(std::move(cb)); // 将回调函数加入待处理的回调函数列表
        pendingFunctors_.emplace_back(std::move(cb)); // 将回调函数加入待处理的回调函数列表
    }
    // 如果不是在创建 EventLoop 的线程中调用 queueInLoop，或者正在执行回调函数，需要唤醒事件循环
    // 这样做是因为，这个线程在执行回调函数的时候，我又在回调函数数组中添加了新的回调函数，这时候就需要唤醒事件循环，及时执行新的回调函数
    if (!isInLoopThread() || callingPendingFunctors_) 
    {
        wakeup(); // 唤醒事件循环，确保能够及时执行回调函数
    }
}

TimerId EventLoop::runAt(std::chrono::steady_clock::time_point when, Functor cb)
{
    return timerQueue_->addTimer(cb, when, std::chrono::milliseconds(0));
}

TimerId EventLoop::runAfter(std::chrono::milliseconds delay, Functor cb)
{
    return runAt(std::chrono::steady_clock::now() + delay, cb);
}

TimerId EventLoop::runEvery(std::chrono::milliseconds interval, Functor cb)
{
    return timerQueue_->addTimer(cb,
                                 std::chrono::steady_clock::now() + interval,
                                 interval);
}

void EventLoop::cancel(TimerId timer_id)
{
    timerQueue_->cancel(timer_id);
}

void EventLoop::updateChannel(Channel *channel)
{
    poller_->updateChannel(channel); // 调用 poller 的 updateChannel 方法，更新 channel 的状态
}

void EventLoop::removeChannel(Channel *channel)
{
    poller_->removeChannel(channel); // 调用 poller 的 removeChannel 方法，删除 channel
}
bool EventLoop::hasChannel(Channel *channel)
{
    return poller_->hasChannel(channel); // 调用 poller 的 hasChannel 方法，检查 channel 是否存在
}
