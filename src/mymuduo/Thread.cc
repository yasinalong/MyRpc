#include "Thread.h"
#include "CurrentThread.h"
#include <semaphore.h>
#include <exception>

std::atomic_int32_t Thread::numThreads_(0);
Thread::Thread(ThreadFunc func,const std::string& name):name_(name), started_(false)
                                                        , joined_(false), tid_(0)
                                                        ,func_(std::move(func))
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
    try
    {
        thread_ = std::make_shared<std::thread>(
        [this,&sem]()
        {
            tid_ = CurrentThread::tid();
            sem_post(&sem);
            func_();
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
        thread_->join();
    }
}
void Thread::setDefaultname()
{
    if (name_.empty())
    {
        name_ = "Thread" + std::to_string(++numThreads_);
    }
}
