#ifndef MPRPCCHANNEL_H
#define MPRPCCHANNEL_H

#include "rpcgovernance.h"

#include <google/protobuf/message.h>
#include <google/protobuf/service.h>

#include <chrono>
#include <cstddef>
#include <functional>
#include <memory>

struct MprpcChannelOptions {
    std::chrono::milliseconds default_timeout;
    std::chrono::milliseconds connect_timeout;
    std::size_t max_in_flight_per_endpoint;
    std::size_t max_pending_send_bytes_per_endpoint;
    std::size_t executor_threads;
    std::size_t executor_queue_capacity;
    unsigned int max_retries;
    std::shared_ptr<mprpc::Resolver> resolver;
    std::shared_ptr<mprpc::LoadBalancer> load_balancer;
    std::function<std::shared_ptr<mprpc::LoadBalancer>()> load_balancer_factory;
    std::shared_ptr<mprpc::MetricsSink> metrics;
    std::shared_ptr<mprpc::TransportCredentials> credentials;
    mprpc::CircuitBreakerConfig circuit_breaker;
    mprpc::RetryBudgetConfig retry_budget;

    MprpcChannelOptions();
};

class MprpcChannel : public google::protobuf::RpcChannel
{
public:
    struct Impl;

    MprpcChannel();
    explicit MprpcChannel(const MprpcChannelOptions &options);
    ~MprpcChannel() override;

    void CallMethod(const google::protobuf::MethodDescriptor *method,
                    google::protobuf::RpcController *controller,
                    const google::protobuf::Message *request,
                    google::protobuf::Message *response,
                    google::protobuf::Closure *done) override;

    void AddInterceptor(const std::shared_ptr<mprpc::ClientInterceptor> &interceptor);

private:
    std::shared_ptr<Impl> impl_;
};

#endif // MPRPCCHANNEL_H
