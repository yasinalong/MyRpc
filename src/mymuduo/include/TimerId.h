#ifndef MYMUDUO_TIMERID_H
#define MYMUDUO_TIMERID_H

#include <cstdint>

class TimerQueue;

class TimerId
{
public:
    TimerId() : sequence_(0) {}
    bool valid() const { return sequence_ != 0; }

private:
    friend class TimerQueue;
    explicit TimerId(std::uint64_t sequence) : sequence_(sequence) {}
    std::uint64_t sequence_;
};

#endif // MYMUDUO_TIMERID_H
