#ifndef MYMUDUO_TIMERQUEUE_H
#define MYMUDUO_TIMERQUEUE_H

#include "TimerId.h"
#include "nocopyable.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <set>

class Channel;
class EventLoop;

class TimerQueue : public nocopyable
{
public:
    using Clock = std::chrono::steady_clock;
    using TimePoint = Clock::time_point;
    using TimerCallback = std::function<void()>;

    explicit TimerQueue(EventLoop *loop);
    ~TimerQueue();

    TimerId addTimer(const TimerCallback &callback,
                     TimePoint when,
                     std::chrono::milliseconds interval);
    void cancel(TimerId timer_id);

private:
    struct Timer {
        TimerCallback callback;
        TimePoint expiration;
        std::chrono::milliseconds interval;
        std::uint64_t sequence;

        bool repeating() const { return interval.count() > 0; }
    };

    using EntryKey = std::pair<TimePoint, std::uint64_t>;
    using TimerPtr = std::shared_ptr<Timer>;
    using TimerMap = std::map<EntryKey, TimerPtr>;

    void addTimerInLoop(const TimerPtr &timer);
    void cancelInLoop(std::uint64_t sequence);
    void handleRead();
    void resetTimerFd();

    EventLoop *loop_;
    int timer_fd_;
    std::unique_ptr<Channel> timer_channel_;
    TimerMap timers_;
    std::map<std::uint64_t, TimerMap::iterator> active_timers_;
    bool calling_expired_;
    std::set<std::uint64_t> cancelled_during_callbacks_;
    static std::atomic<std::uint64_t> next_sequence_;
};

#endif // MYMUDUO_TIMERQUEUE_H
