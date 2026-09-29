#include "rpcexecutor.h"

#include "Log/Logging.h"

#include <exception>

namespace mprpc {

struct RpcExecutor::State
{
    State(std::size_t queue_capacity, const std::string &executor_name)
        : capacity(queue_capacity == 0 ? 1 : queue_capacity),
          name(executor_name),
          accepting(true),
          stopping(false),
          drain(true),
          active_tasks(0)
    {
    }

    const std::size_t capacity;
    const std::string name;
    mutable std::mutex mutex;
    std::condition_variable work_available;
    std::queue<Task> tasks;
    bool accepting;
    bool stopping;
    bool drain;
    std::size_t active_tasks;
};

RpcExecutor::RpcExecutor(std::size_t thread_count,
                         std::size_t queue_capacity,
                         const std::string &name)
    : state_(new State(queue_capacity, name))
{
    if (thread_count == 0) thread_count = 1;
    workers_.reserve(thread_count);
    for (std::size_t index = 0; index < thread_count; ++index)
    {
        const std::shared_ptr<State> state = state_;
        workers_.push_back(std::thread(
            [state, index] { RpcExecutor::WorkerLoop(state, index); }));
    }
}

RpcExecutor::~RpcExecutor()
{
    Shutdown(true);
}

bool RpcExecutor::Submit(const Task &task)
{
    if (!task || !state_) return false;
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        if (!state_->accepting ||
            state_->tasks.size() >= state_->capacity)
            return false;
        state_->tasks.push(task);
    }
    state_->work_available.notify_one();
    return true;
}

void RpcExecutor::Shutdown(bool drain, bool wait)
{
    const std::shared_ptr<State> state = state_;
    if (!state) return;
    {
        std::lock_guard<std::mutex> lock(state->mutex);
        state->accepting = false;
        state->stopping = true;
        state->drain = drain;
        if (!drain)
        {
            std::queue<Task> empty;
            state->tasks.swap(empty);
        }
    }
    state->work_available.notify_all();
    const std::thread::id current = std::this_thread::get_id();
    for (std::thread &worker : workers_)
    {
        if (!worker.joinable()) continue;
        if (!wait || worker.get_id() == current)
            worker.detach();
        else
            worker.join();
    }
    workers_.clear();
    state_.reset();
}

std::size_t RpcExecutor::QueueSize() const
{
    const std::shared_ptr<State> state = state_;
    if (!state) return 0;
    std::lock_guard<std::mutex> lock(state->mutex);
    return state->tasks.size();
}

std::size_t RpcExecutor::ActiveTasks() const
{
    const std::shared_ptr<State> state = state_;
    if (!state) return 0;
    std::lock_guard<std::mutex> lock(state->mutex);
    return state->active_tasks;
}

void RpcExecutor::WorkerLoop(const std::shared_ptr<State> &state,
                             std::size_t)
{
    while (true)
    {
        Task task;
        {
            std::unique_lock<std::mutex> lock(state->mutex);
            state->work_available.wait(lock, [state] {
                return state->stopping || !state->tasks.empty();
            });
            if (state->stopping &&
                (!state->drain || state->tasks.empty()))
                return;
            task = state->tasks.front();
            state->tasks.pop();
            ++state->active_tasks;
        }
        try
        {
            task();
        }
        catch (const std::exception &exception)
        {
            LOG_ERROR << "executor=" << state->name
                      << " task exception=" << exception.what();
        }
        catch (...)
        {
            LOG_ERROR << "executor=" << state->name
                      << " task exception=unknown";
        }
        {
            std::lock_guard<std::mutex> lock(state->mutex);
            --state->active_tasks;
        }
    }
}

} // namespace mprpc
