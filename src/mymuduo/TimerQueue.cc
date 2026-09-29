#include "TimerQueue.h"

#include "Channel.h"
#include "EventLoop.h"
#include "Logging.h"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <exception>
#include <limits>
#include <sys/timerfd.h>
#include <unistd.h>
#include <vector>

std::atomic<std::uint64_t> TimerQueue::next_sequence_(1);

namespace {

int CreateTimerFd()
{
    const int fd = ::timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
    if (fd < 0)
    {
        LOG_FATAL << "timerfd_create failed: " << std::strerror(errno);
    }
    return fd;
}

timespec ToTimespec(TimerQueue::TimePoint expiration)
{
    TimerQueue::Clock::duration delay = expiration - TimerQueue::Clock::now();
    if (delay < std::chrono::microseconds(100))
        delay = std::chrono::microseconds(100);
    const std::chrono::nanoseconds nanoseconds =
        std::chrono::duration_cast<std::chrono::nanoseconds>(delay);
    timespec value;
    value.tv_sec = static_cast<time_t>(nanoseconds.count() / 1000000000LL);
    value.tv_nsec = static_cast<long>(nanoseconds.count() % 1000000000LL);
    return value;
}

} // namespace

TimerQueue::TimerQueue(EventLoop *loop)
    : loop_(loop),
      timer_fd_(CreateTimerFd()),
      timer_channel_(new Channel(loop, timer_fd_)),
      calling_expired_(false)
{
    timer_channel_->setReadCallback(std::bind(&TimerQueue::handleRead, this));
    timer_channel_->enableReading();
}

TimerQueue::~TimerQueue()
{
    timer_channel_->disableAll();
    timer_channel_->remove();
    ::close(timer_fd_);
}

TimerId TimerQueue::addTimer(const TimerCallback &callback,
                             TimePoint when,
                             std::chrono::milliseconds interval)
{
    const std::uint64_t sequence = next_sequence_.fetch_add(1);
    const TimerPtr timer(new Timer{callback, when, interval, sequence});
    loop_->runInLoop([this, timer] { addTimerInLoop(timer); });
    return TimerId(sequence);
}

void TimerQueue::cancel(TimerId timer_id)
{
    if (!timer_id.valid()) return;
    const std::uint64_t sequence = timer_id.sequence_;
    loop_->runInLoop([this, sequence] { cancelInLoop(sequence); });
}

void TimerQueue::addTimerInLoop(const TimerPtr &timer)
{
    const bool earliest = timers_.empty() ||
                          timer->expiration < timers_.begin()->second->expiration;
    const EntryKey key(timer->expiration, timer->sequence);
    const TimerMap::iterator inserted = timers_.insert(std::make_pair(key, timer)).first;
    active_timers_[timer->sequence] = inserted;
    if (earliest) resetTimerFd();
}

void TimerQueue::cancelInLoop(std::uint64_t sequence)
{
    const auto found = active_timers_.find(sequence);
    if (found != active_timers_.end())
    {
        const bool earliest = found->second == timers_.begin();
        timers_.erase(found->second);
        active_timers_.erase(found);
        if (earliest) resetTimerFd();
    }
    else if (calling_expired_)
    {
        cancelled_during_callbacks_.insert(sequence);
    }
}

void TimerQueue::handleRead()
{
    std::uint64_t expirations = 0;
    const ssize_t count = ::read(timer_fd_, &expirations, sizeof(expirations));
    if (count != static_cast<ssize_t>(sizeof(expirations)) && errno != EAGAIN)
    {
        LOG_ERROR << "timerfd read failed: " << std::strerror(errno);
    }

    const TimePoint now = Clock::now();
    std::vector<TimerPtr> expired;
    const EntryKey boundary(now, std::numeric_limits<std::uint64_t>::max());
    TimerMap::iterator end = timers_.upper_bound(boundary);
    for (TimerMap::iterator it = timers_.begin(); it != end; ++it)
    {
        expired.push_back(it->second);
        active_timers_.erase(it->second->sequence);
    }
    timers_.erase(timers_.begin(), end);

    calling_expired_ = true;
    cancelled_during_callbacks_.clear();
    for (const TimerPtr &timer : expired)
    {
        if (!timer->callback) continue;
        try
        {
            timer->callback();
        }
        catch (const std::exception &exception)
        {
            LOG_ERROR << "timer callback exception: " << exception.what();
        }
        catch (...)
        {
            LOG_ERROR << "timer callback exception: unknown";
        }
    }
    calling_expired_ = false;

    for (const TimerPtr &timer : expired)
    {
        if (timer->repeating() &&
            cancelled_during_callbacks_.count(timer->sequence) == 0)
        {
            timer->expiration = Clock::now() + timer->interval;
            const EntryKey key(timer->expiration, timer->sequence);
            const TimerMap::iterator inserted =
                timers_.insert(std::make_pair(key, timer)).first;
            active_timers_[timer->sequence] = inserted;
        }
    }
    resetTimerFd();
}

void TimerQueue::resetTimerFd()
{
    itimerspec value;
    std::memset(&value, 0, sizeof(value));
    if (!timers_.empty())
    {
        value.it_value = ToTimespec(timers_.begin()->second->expiration);
    }
    if (::timerfd_settime(timer_fd_, 0, &value, nullptr) < 0)
    {
        LOG_ERROR << "timerfd_settime failed: " << std::strerror(errno);
    }
}
