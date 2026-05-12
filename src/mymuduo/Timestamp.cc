#include "Timestamp.h"
#include <stdio.h>
#include <iostream>
#include <sys/time.h>
Timestamp::Timestamp() : microSecondsSinceEpoch_(0) {}
Timestamp::Timestamp(int64_t microSecondsSinceEpoch) : microSecondsSinceEpoch_(microSecondsSinceEpoch) {}
int64_t Timestamp::getMicroSecondsSinceEpoch() const
{
    return microSecondsSinceEpoch_;
}
/*这里使用的是 utc 的时间 */
std::string Timestamp::toString() const
{
    // char buf[128] = {0};
    // tm* tm_time = localtime(&microSecondsSinceEpoch_);

    // snprintf(buf, sizeof(buf), "%4d-%02d-%02d %02d:%02d:%02d"
    //                         , tm_time->tm_year + 1900
    //                         , tm_time->tm_mon + 1
    //                         , tm_time->tm_mday
    //                         , tm_time->tm_hour
    //                         , tm_time->tm_min
    //                         , tm_time->tm_sec);
    // return std::string(buf);
    char buf[128] = {0};
    // 将微秒转换为秒，用于格式化年月日时分秒
    time_t seconds = static_cast<time_t>(microSecondsSinceEpoch_ / 1000000);
    // 获取微秒部分，用于显示高精度时间
    int microseconds = static_cast<int>(microSecondsSinceEpoch_ % 1000000);
    
    struct tm tm_time;
    // 使用 gmtime_r 替代 localtime，保证线程安全且获取 UTC 时间
    gmtime_r(&seconds, &tm_time);

    // 格式化输出，包含微秒，并以 Z 结尾代表 UTC 时间
    snprintf(buf, sizeof(buf), "%04d-%02d-%02d %02d:%02d:%02d.%06dZ",
             tm_time.tm_year + 1900,
             tm_time.tm_mon + 1,
             tm_time.tm_mday,
             tm_time.tm_hour,
             tm_time.tm_min,
             tm_time.tm_sec,
             microseconds);
    return std::string(buf);
}
Timestamp Timestamp::now()
{
    struct timeval tv;
    // 获取微秒级精度的当前时间
    gettimeofday(&tv, nullptr);
    int64_t microSeconds = static_cast<int64_t>(tv.tv_sec) * 1000000 + tv.tv_usec;
    return Timestamp(microSeconds);
}


// int main()
// {
//     Timestamp timestamp = Timestamp::now();
//     std::cout << timestamp.toString() << std::endl;
//     return 0;
// }