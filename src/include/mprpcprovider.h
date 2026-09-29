#ifndef MPRPCPROVIDER_H
#define MPRPCPROVIDER_H

#include "Buffer.h"
#include "EventLoop.h"
#include "TcpServer.h"
#include "TimerId.h"
#include "mprpccontroller.h"
#include "rpcexecutor.h"
#include "rpcgovernance.h"
#include "rpcprotocol.h"

#include <google/protobuf/descriptor.h>
#include <google/protobuf/message.h>
#include <google/protobuf/service.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

class RpcProvider
{
public:
    RpcProvider();
    ~RpcProvider();

    void NotifyService(google::protobuf::Service *service);
    void Run();
    void Stop(std::chrono::milliseconds grace = std::chrono::milliseconds(5000));

    void AddInterceptor(const std::shared_ptr<mprpc::ServerInterceptor> &interceptor);
    void SetMetricsSink(const std::shared_ptr<mprpc::MetricsSink> &metrics);
    void SetRegistry(const std::shared_ptr<mprpc::Registry> &registry);
    void SetRuntimeLimits(std::size_t max_in_flight,
                          std::size_t worker_threads,
                          std::size_t worker_queue_capacity);

private:
    struct ServiceInfo {
        google::protobuf::Service *service;
        std::unordered_map<std::string, const google::protobuf::MethodDescriptor *> methods;
        ServiceInfo() : service(nullptr) {}
    };

    struct ActiveCall {
        std::shared_ptr<MprpcController> controller;
        std::function<void()> finish;
        TimerId deadline_timer;
        EventLoop *timer_loop;

        ActiveCall() : timer_loop(nullptr) {}
    };

    void OnConnection(const TcpConnectionPtr &conn);
    void OnMessage(const TcpConnectionPtr &conn, Buffer *buffer, Timestamp receive_time);
    void HandleRequest(const TcpConnectionPtr &conn, const mprpc::RpcFrame &frame);
    void SendRpcResponse(const TcpConnectionPtr &conn,
                         std::uint64_t request_id,
                         const mprpc::RpcCallContext &context,
                         const std::shared_ptr<google::protobuf::Message> &request,
                         const std::shared_ptr<google::protobuf::Message> &response,
                         const std::shared_ptr<MprpcController> &controller);
    void SendStatus(const TcpConnectionPtr &conn,
                    std::uint64_t request_id,
                    mprpc::RpcStatusCode status,
                    const std::string &message,
                    const std::string &body = std::string(),
                    const mprpc::Metadata &metadata = mprpc::Metadata());
    void FinishActiveCall(const TcpConnectionPtr &conn, std::uint64_t request_id);
    void ForceFinishActiveCalls();
    std::string ActiveCallKey(const TcpConnectionPtr &conn, std::uint64_t request_id) const;

    EventLoop loop_;
    std::unique_ptr<TcpServer> server_;
    std::shared_ptr<mprpc::Registry> registry_;
    std::vector<mprpc::ServiceInstance> registered_instances_;
    std::unordered_map<std::string, ServiceInfo> services_;

    std::atomic_bool accepting_;
    std::atomic<std::size_t> in_flight_;
    std::size_t configured_max_in_flight_;
    std::size_t configured_worker_threads_;
    std::size_t configured_worker_queue_capacity_;
    bool runtime_limits_explicit_;
    std::unique_ptr<mprpc::ConcurrencyLimiter> admission_;
    std::unique_ptr<mprpc::RpcExecutor> executor_;
    std::mutex lifecycle_mutex_;
    std::condition_variable drained_condition_;

    std::mutex active_mutex_;
    std::map<std::string, ActiveCall> active_calls_;
    std::mutex interceptor_mutex_;
    std::vector<std::shared_ptr<mprpc::ServerInterceptor>> interceptors_;
    std::shared_ptr<mprpc::MetricsSink> metrics_;
    mprpc::RpcFrameCodec codec_;
};

#endif // MPRPCPROVIDER_H
