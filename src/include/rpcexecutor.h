#ifndef MPRPC_RPCEXECUTOR_H
#define MPRPC_RPCEXECUTOR_H

#include <condition_variable>
#include <cstddef>
#include <functional>
#include <mutex>
#include <queue>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace mprpc {

class RpcExecutor
{
public:
    using Task = std::function<void()>;

    RpcExecutor(std::size_t thread_count,
                std::size_t queue_capacity,
                const std::string &name);
    ~RpcExecutor();

    bool Submit(const Task &task);
    void Shutdown(bool drain = true, bool wait = true);
    std::size_t QueueSize() const;
    std::size_t ActiveTasks() const;

private:
    struct State;
    static void WorkerLoop(const std::shared_ptr<State> &state,
                           std::size_t index);

    std::shared_ptr<State> state_;
    std::vector<std::thread> workers_;
};

} // namespace mprpc

#endif // MPRPC_RPCEXECUTOR_H
