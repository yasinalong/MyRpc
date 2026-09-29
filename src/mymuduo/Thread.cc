#include "Thread.h"
#include "CurrentThread.h"
#include <semaphore.h>
#include <exception>

std::atomic_int32_t Thread::numThreads_(0);
Thread::Thread(ThreadFunc func, const std::string& name)
    : started_(false),
      joined_(false),
      tid_(0),
      func_(std::move(func)),
      name_(name)
{
    setDefaultname();
}
Thread::~Thread()
{
    if (started_ && !joined_ && thread_ && thread_->joinable())
    {
        thread_->detach();
    }
}

void Thread::start()
{
    if (started_)
    {
        return;
    }
    sem_t sem;
    sem_init(&sem, 0, 0);
    const ThreadFunc function = func_;
    try
    {
        thread_ = std::make_shared<std::thread>(
        [this, &sem, function]()
        {
            tid_ = CurrentThread::tid();
            sem_post(&sem);
            function();
        });
    }
    catch (...)
    {
        sem_destroy(&sem);
        throw;
    }

    started_ = true;
    sem_wait(&sem);
    sem_destroy(&sem);
}
void Thread::join()
{
    if (joined_ || !started_ || !thread_)
    {
        return;
    }
    joined_ = true;
    if (thread_->joinable())
    {
        if (isCurrentThread())
            thread_->detach();
        else
            thread_->join();
    }
}

bool Thread::isCurrentThread() const
{
    return thread_ && thread_->get_id() == std::this_thread::get_id();
}
void Thread::setDefaultname()
{
    if (name_.empty())
    {
        name_ = "Thread" + std::to_string(++numThreads_);
    }
}
