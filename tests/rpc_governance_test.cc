#include "rpcgovernance.h"

#include <cassert>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>

namespace {

class ThrowingMetricsSink : public mprpc::MetricsSink
{
public:
    void Increment(const std::string &, std::uint64_t) override
    {
        throw std::runtime_error("metrics unavailable");
    }

    void Observe(const std::string &, double) override
    {
        throw std::runtime_error("metrics unavailable");
    }
};

mprpc::AttemptResult Result(mprpc::RpcStatusCode status,
                            mprpc::FailureOrigin origin)
{
    mprpc::AttemptResult result;
    result.status = status;
    result.origin = origin;
    return result;
}

} // namespace

int main()
{
    mprpc::ServiceInstance first;
    first.id = "one";
    first.endpoint = "127.0.0.1:1";
    mprpc::ServiceInstance second;
    second.id = "two";
    second.endpoint = "127.0.0.1:2";

    mprpc::RoundRobinLoadBalancer balancer;
    balancer.Apply(std::vector<mprpc::ServiceInstance>{first, second});
    mprpc::RpcCallContext context;
    mprpc::PickResult pick;
    std::string error;
    assert(balancer.Pick(context, &pick, &error));
    assert(pick.instance.id == "one");
    assert(balancer.Pick(context, &pick, &error));
    assert(pick.instance.id == "two");

    mprpc::InMemoryMetricsSink metrics;
    metrics.Increment("calls");
    metrics.Increment("calls", 2);
    metrics.Observe("latency", 1.5);
    assert(metrics.Counters()["calls"] == 3);
    assert(metrics.Observations()["latency"].size() == 1);

    mprpc::InMemoryMetricsSink bounded_metrics(3);
    for (int index = 0; index < 10; ++index)
        bounded_metrics.Observe("latency", index);
    assert(bounded_metrics.Observations()["latency"].size() == 3);

    ThrowingMetricsSink throwing_metrics;
    mprpc::SafeMetricIncrement(&throwing_metrics, "ignored");
    mprpc::SafeMetricObserve(&throwing_metrics, "ignored", 1.0);

    mprpc::Metadata valid_metadata;
    valid_metadata["x-trace-id"] = "42";
    assert(mprpc::ValidateMetadata(valid_metadata, &error));
    mprpc::Metadata invalid_metadata;
    invalid_metadata["x"] = std::string(
        mprpc::kMaxMetadataValueBytes + 1, 'a');
    assert(!mprpc::ValidateMetadata(invalid_metadata, &error));

    mprpc::ConcurrencyLimiter limiter(2);
    assert(limiter.TryAcquire());
    assert(limiter.TryAcquire());
    assert(!limiter.TryAcquire());
    assert(limiter.InFlight() == 2);
    limiter.Release();
    assert(limiter.TryAcquire());
    limiter.Release();
    limiter.Release();
    limiter.Release();
    assert(limiter.InFlight() == 0);

    mprpc::RetryBudgetConfig retry_config;
    retry_config.max_tokens = 2.0;
    retry_config.token_ratio = 0.5;
    retry_config.retry_threshold = 0.0;
    mprpc::RetryBudget retry_budget(retry_config);
    assert(retry_budget.TryConsume());
    assert(retry_budget.TryConsume());
    assert(!retry_budget.TryConsume());
    retry_budget.OnSuccess();
    assert(retry_budget.TryConsume());

    mprpc::CircuitBreakerConfig circuit_config;
    circuit_config.window_size = 4;
    circuit_config.minimum_requests = 4;
    circuit_config.failure_rate_threshold = 0.5;
    circuit_config.open_duration = std::chrono::milliseconds(10);
    circuit_config.max_open_duration = std::chrono::milliseconds(20);
    circuit_config.half_open_max_calls = 2;
    mprpc::CircuitBreaker breaker(circuit_config);
    const mprpc::AttemptResult unavailable = Result(
        mprpc::RPC_STATUS_UNAVAILABLE,
        mprpc::FailureOrigin::kLocalConnect);
    const mprpc::AttemptResult ok = Result(
        mprpc::RPC_STATUS_OK, mprpc::FailureOrigin::kNone);
    assert(breaker.Allow());
    assert(breaker.Record(unavailable) == mprpc::CircuitTransition::kNone);
    assert(breaker.Allow());
    assert(breaker.Record(ok) == mprpc::CircuitTransition::kNone);
    assert(breaker.Allow());
    assert(breaker.Record(unavailable) == mprpc::CircuitTransition::kNone);
    assert(breaker.Allow());
    assert(breaker.Record(ok) == mprpc::CircuitTransition::kOpened);
    assert(breaker.State() == mprpc::CircuitState::kOpen);
    assert(!breaker.Allow());
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    mprpc::CircuitTransition transition = mprpc::CircuitTransition::kNone;
    assert(breaker.Allow(&transition));
    assert(transition == mprpc::CircuitTransition::kHalfOpened);
    assert(breaker.Allow());
    assert(!breaker.Allow());
    assert(breaker.Record(ok) == mprpc::CircuitTransition::kNone);
    assert(breaker.Record(ok) == mprpc::CircuitTransition::kClosed);
    assert(breaker.State() == mprpc::CircuitState::kClosed);

    mprpc::RoundRobinLoadBalancer::OutlierDetectionConfig outlier_config;
    outlier_config.consecutive_failures = 1;
    outlier_config.base_ejection_time = std::chrono::milliseconds(10);
    outlier_config.max_ejection_time = std::chrono::milliseconds(10);
    outlier_config.max_ejection_percent = 50;
    mprpc::RoundRobinLoadBalancer outlier_balancer(outlier_config);
    outlier_balancer.Apply(
        std::vector<mprpc::ServiceInstance>{first, second});
    mprpc::PickResult first_pick;
    assert(outlier_balancer.Pick(context, &first_pick, &error));
    assert(first_pick.instance.id == "one");
    first_pick.on_complete(unavailable);

    mprpc::PickResult second_pick;
    assert(outlier_balancer.Pick(context, &second_pick, &error));
    assert(second_pick.instance.id == "two");
    // The max-ejection percentage prevents both endpoints being removed.
    second_pick.on_complete(unavailable);
    mprpc::PickResult still_available;
    assert(outlier_balancer.Pick(context, &still_available, &error));
    assert(still_available.instance.id == "two");
    still_available.on_complete(ok);

    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    mprpc::PickResult half_open;
    assert(outlier_balancer.Pick(context, &half_open, &error));
    assert(half_open.instance.id == "one");
    half_open.on_complete(Result(
        mprpc::RPC_STATUS_INVALID_ARGUMENT,
        mprpc::FailureOrigin::kRemoteApplication));
    mprpc::PickResult after_remote_response;
    assert(outlier_balancer.Pick(context, &after_remote_response, &error));
    assert(after_remote_response.instance.id == "two");
    after_remote_response.on_complete(ok);
    assert(outlier_balancer.Pick(context, &after_remote_response, &error));
    assert(after_remote_response.instance.id == "one");

    assert(mprpc::StatusCodeName(mprpc::RPC_STATUS_UNAVAILABLE) == "UNAVAILABLE");
    std::cout << "rpc_governance_test passed" << std::endl;
    return 0;
}
