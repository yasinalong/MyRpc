#ifndef ASNCLOGGING_H
#define ASNCLOGGING_H
#include "LogStream.h"
#include "Thread.h"
#include <condition_variable>
#include <mutex>
#include <atomic>
#include <semaphore.h>
#include <string>
#include <vector>
#include <memory>


class AsyncLogging //: nocopyable
{
public:
    AsyncLogging(const std::string &basename, off_t rollSize, int flushInterval = 3);
    ~AsyncLogging();

    void append(const char *logline, int len);

    // 启动后台日志线程，并等待线程完成初始化。
    void start()
    {
        if (running_)
        {
            return;
        }
        running_ = true;
        thread_.start();
        sem_wait(&latch_); // 等待后台线程完成初始化，确保日志系统准备就绪后主线程才继续执行。
    }
    // 通知后台线程退出并回收线程资源。
    void stop()
    {
        if (!running_)
        {
            return;
        }
        running_ = false;
        cond_.notify_all();
        thread_.join();
    }

    void flushThreadlocal();
    using Buffer = FixedBuffer<kLargeBuffer>;
    using BufferPtr = std::unique_ptr<Buffer>;
    using BufferVector = std::vector<BufferPtr>;
private:
    void threadFunc();


    const int flushInterval_;    // 日志刷新间隔，单位为秒。
    std::atomic<bool> running_;  // 日志线程是否正在运行的标志。
    const std::string basename_; // 日志文件的基本名称，实际文件名会根据时间戳和滚动策略生成。
    const off_t rollSize_;       // 日志文件滚动大小，超过该大小会创建新文件。
    Thread thread_;              // 后台日志线程对象。
    sem_t latch_;                // 线程同步信号量，确保后台线程完成初始化后主线程才继续执行。
    BufferPtr currentBuffer_; // 当前正在使用的日志缓冲区，前台线程写日志时直接写这个 buffer，直到它满了才换一个。
    BufferPtr nextBuffer_;    // 预备的下一个日志缓冲区，当 currentBuffer_ 满了之后，直接切换到 nextBuffer_，避免频繁分配内存。

    std::mutex mutex_;
    std::condition_variable cond_;

    BufferVector buffers_ ;// 已满的日志缓冲区列表，等待后台线程处理。
};

#endif // ASNCLOGGING_H