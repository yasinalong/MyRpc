#ifndef LOGFILE_H
#define LOGFILE_H
#include <string>
#include <sys/types.h>
#include <memory>
#include <mutex>
#include "AppendFile.h"
#include "nocopyable.h"
class LogFile  : public nocopyable
{
public:
    LogFile(const std::string &basename
        , off_t rollSize
        , bool threadSafe = true
        , int flushInterval = 3
        , int checkEveryN = 1024);
    ~LogFile();

    void append(const char *logline, int len);
    void flush();
    bool rollFile();

private:
    void append_unlocked(const char *logline, int len);
    static std::string getLogFileName(const std::string &basename, time_t *now);

    const std::string basename_;
    const off_t rollSize_;
    const int flushInterval_;
    const int checkEveryN_;

    int count_;

    std::unique_ptr<std::mutex> mutex_; // 如果线程安全，才会创建 mutex_，否则为 nullptr。
    time_t startOfPeriod_;              // 滚动周期的开始时间，单位秒
    time_t lastRoll_;                   // 上次滚动时间，单位秒
    time_t lastFlush_;                  // 上次滚动和刷新时间，单位秒
    std::unique_ptr<AppendFile> file_;  // 日志文件的实际写入对象，封装了文件操作细节。

    const static int kRollPerSeconds_ = 60 * 60 * 24; // 每天滚动一个日志文件
};

#endif // LOGFILE_H
