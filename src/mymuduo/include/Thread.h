#ifndef THREAD_H
#define THREAD_H
#include "nocopyable.h"
#include <thread>
#include <memory>
#include <functional>
#include <atomic>
#include <unistd.h>
#include <string>
class Thread : public nocopyable
{
public:
    using ThreadFunc = std::function<void()>;
    explicit Thread(ThreadFunc func, const std::string &name = std::string());
    ~Thread();

    void start();
    void join();
    bool isCurrentThread() const;

    void setDefaultname();

    static int32_t numCreated() { return numThreads_; }

private:
    bool started_; // 表示线程是否已经启动
    bool joined_;  // 表示线程是否已经结束
    pid_t tid_;
    std::shared_ptr<std::thread> thread_;
    ThreadFunc func_;
    std::string name_;
    static std::atomic_int32_t numThreads_;
};
#endif // THREAD_H
