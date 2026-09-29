#include "EventLoopThread.h"

EventLoopThread::EventLoopThread(const ThreadInitCallback &cb, const std::string &name)
    : state_(new State()),
      thread_(std::bind(&EventLoopThread::threadFunc, state_, cb), name)
{
}
EventLoopThread::~EventLoopThread()
{
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        if (state_->loop != nullptr) state_->loop->quit();
    }
    thread_.join();
}

EventLoop *EventLoopThread::startLoop()
{
    thread_.start();

    {
        std::unique_lock<std::mutex> lock(state_->mutex);
        while (state_->loop == nullptr && !state_->initialization_error)
        {
            state_->condition.wait(lock);
        }
        if (state_->initialization_error)
            std::rethrow_exception(state_->initialization_error);
        return state_->loop;
    }
}
void EventLoopThread::threadFunc(
    const std::shared_ptr<State> &state,
    const ThreadInitCallback &callback)
{
    std::unique_ptr<EventLoop> loop;
    try
    {
        loop.reset(new EventLoop());
        if (callback)//threadInitCallback()
            callback(loop.get());
    }
    catch (...)
    {
        std::lock_guard<std::mutex> lock(state->mutex);
        state->initialization_error = std::current_exception();
        state->condition.notify_all();
        return;
    }

    {
        std::lock_guard<std::mutex> lock(state->mutex);
        state->loop = loop.get();
        state->condition.notify_one();
    }

    try
    {
        loop->loop();
    }
    catch (...)
    {
        std::lock_guard<std::mutex> lock(state->mutex);
        state->initialization_error = std::current_exception();
    }
    {
        // Clear the published pointer before destroying the EventLoop so a
        // concurrent owner destructor can never call quit() through a stale
        // pointer.
        std::lock_guard<std::mutex> lock(state->mutex);
        state->loop = nullptr;
        state->condition.notify_all();
    }
}
