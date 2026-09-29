#ifndef MPRPC_RPCGOVERNANCE_H
#define MPRPC_RPCGOVERNANCE_H

#include "rpcheader.pb.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace mprpc {

using Metadata = std::map<std::string, std::string>;

static const std::size_t kMaxMetadataEntries = 64;
static const std::size_t kMaxMetadataKeyBytes = 128;
static const std::size_t kMaxMetadataValueBytes = 8192;
static const std::size_t kMaxMetadataTotalBytes = 64U * 1024U;

bool ValidateMetadata(const Metadata &metadata, std::string *error = nullptr);

struct RpcCallContext {
    std::uint64_t request_id;
    std::string service;
    std::string method;
    std::string endpoint;
    Metadata metadata;
    std::chrono::steady_clock::time_point started_at;

    RpcCallContext() : request_id(0), started_at(std::chrono::steady_clock::now()) {}
};

enum class FailureOrigin {
    kNone,
    kResolver,
    kLocalConnect,
    kLocalReset,
    kLocalTimeout,
    kProtocol,
    kRemoteOverload,
    kRemoteApplication,
    kClient
};

struct AttemptResult {
    RpcStatusCode status;
    FailureOrigin origin;
    std::chrono::microseconds latency;
    bool bytes_sent;
    bool response_committed;

    AttemptResult()
        : status(RPC_STATUS_UNKNOWN),
          origin(FailureOrigin::kNone),
          latency(0),
          bytes_sent(false),
          response_committed(false) {}
};

class ClientInterceptor {
public:
    virtual ~ClientInterceptor() {}
    virtual bool BeforeCall(RpcCallContext *context, std::string *error) = 0;
    virtual void AfterCall(const RpcCallContext &context,
                           RpcStatusCode status,
                           const std::string &message) = 0;
};

class ServerInterceptor {
public:
    virtual ~ServerInterceptor() {}
    virtual bool BeforeCall(RpcCallContext *context, std::string *error) = 0;
    virtual void AfterCall(const RpcCallContext &context,
                           RpcStatusCode status,
                           const std::string &message) = 0;
};

class MetricsSink {
public:
    virtual ~MetricsSink() {}
    virtual void Increment(const std::string &name, std::uint64_t value = 1) = 0;
    virtual void Observe(const std::string &name, double value) = 0;
};

class NullMetricsSink : public MetricsSink {
public:
    void Increment(const std::string &, std::uint64_t = 1) override {}
    void Observe(const std::string &, double) override {}
};

class InMemoryMetricsSink : public MetricsSink {
public:
    explicit InMemoryMetricsSink(
        std::size_t max_observations_per_metric = 10000);

    void Increment(const std::string &name, std::uint64_t value = 1) override;
    void Observe(const std::string &name, double value) override;

    std::map<std::string, std::uint64_t> Counters() const;
    std::map<std::string, std::vector<double>> Observations() const;

private:
    std::size_t max_observations_per_metric_;
    mutable std::mutex mutex_;
    std::map<std::string, std::uint64_t> counters_;
    std::map<std::string, std::vector<double>> observations_;
};

// Monitoring must never change the result of an RPC. These helpers isolate
// user-provided sink failures from transport and call state machines.
void SafeMetricIncrement(MetricsSink *sink,
                         const std::string &name,
                         std::uint64_t value = 1) noexcept;
void SafeMetricObserve(MetricsSink *sink,
                       const std::string &name,
                       double value) noexcept;

// The first milestone uses plaintext sockets.  Keeping socket setup behind this
// interface prevents TLS/mTLS from leaking into Channel or transport logic.
class TransportCredentials {
public:
    virtual ~TransportCredentials() {}
    virtual bool ConfigureSocket(int socket_fd, bool client, std::string *error) = 0;
};

class InsecureTransportCredentials : public TransportCredentials {
public:
    bool ConfigureSocket(int, bool, std::string *) override { return true; }
};

struct ServiceInstance {
    std::string id;
    std::string service;
    std::string endpoint;
    std::string version;
    std::string zone;
    int weight;
    Metadata metadata;

    ServiceInstance() : weight(100) {}
};

class Registry {
public:
    virtual ~Registry() {}
    virtual bool Register(const ServiceInstance &instance, std::string *error) = 0;
    virtual void Unregister(const ServiceInstance &instance) = 0;
};

class Resolver {
public:
    using UpdateCallback = std::function<void(const std::vector<ServiceInstance> &)>;
    virtual ~Resolver() {}
    virtual std::vector<ServiceInstance> Resolve(const std::string &service,
                                                 std::string *error) = 0;
    virtual void Watch(const std::string &service, const UpdateCallback &callback) = 0;
};

struct PickResult {
    ServiceInstance instance;
    std::function<void(const AttemptResult &)> on_complete;
};

class LoadBalancer {
public:
    virtual ~LoadBalancer() {}
    virtual void Apply(const std::vector<ServiceInstance> &instances) = 0;
    virtual bool Pick(const RpcCallContext &context, PickResult *result, std::string *error) = 0;
};

class RoundRobinLoadBalancer : public LoadBalancer {
public:
    struct OutlierDetectionConfig {
        unsigned int consecutive_failures;
        std::chrono::milliseconds base_ejection_time;
        std::chrono::milliseconds max_ejection_time;
        unsigned int max_ejection_percent;

        OutlierDetectionConfig();
    };

    explicit RoundRobinLoadBalancer(
        const OutlierDetectionConfig &config = OutlierDetectionConfig());
    void Apply(const std::vector<ServiceInstance> &instances) override;
    bool Pick(const RpcCallContext &context, PickResult *result, std::string *error) override;

private:
    struct EndpointHealth {
        unsigned int consecutive_failures;
        unsigned int ejection_count;
        std::chrono::steady_clock::time_point ejected_until;
        bool half_open_probe;

        EndpointHealth()
            : consecutive_failures(0),
              ejection_count(0),
              ejected_until(std::chrono::steady_clock::time_point::min()),
              half_open_probe(false) {}
    };

    std::string InstanceKey(const ServiceInstance &instance) const;
    bool CountsAsOutlierFailure(const AttemptResult &result) const;
    void RecordResult(const std::string &instance_key, const AttemptResult &result);

    mutable std::mutex mutex_;
    std::vector<ServiceInstance> instances_;
    std::size_t next_;
    OutlierDetectionConfig config_;
    std::map<std::string, EndpointHealth> health_;
};

enum class CircuitState {
    kClosed,
    kOpen,
    kHalfOpen
};

enum class CircuitTransition {
    kNone,
    kOpened,
    kHalfOpened,
    kClosed
};

struct CircuitBreakerConfig {
    std::size_t window_size;
    std::size_t minimum_requests;
    double failure_rate_threshold;
    std::chrono::milliseconds open_duration;
    std::chrono::milliseconds max_open_duration;
    unsigned int half_open_max_calls;

    CircuitBreakerConfig();
};

class CircuitBreaker {
public:
    explicit CircuitBreaker(
        const CircuitBreakerConfig &config = CircuitBreakerConfig());

    bool Allow(CircuitTransition *transition = nullptr);
    CircuitTransition Record(const AttemptResult &result);
    CircuitState State() const;

private:
    bool CountsAsFailure(const AttemptResult &result) const;
    bool CountsAsSample(const AttemptResult &result) const;
    void Open(std::chrono::steady_clock::time_point now);

    CircuitBreakerConfig config_;
    mutable std::mutex mutex_;
    CircuitState state_;
    std::deque<bool> samples_;
    std::size_t failure_count_;
    unsigned int open_count_;
    std::chrono::steady_clock::time_point open_until_;
    unsigned int half_open_in_flight_;
    unsigned int half_open_successes_;
};

struct RetryBudgetConfig {
    double max_tokens;
    double token_ratio;
    double retry_threshold;

    RetryBudgetConfig();
};

class RetryBudget {
public:
    explicit RetryBudget(const RetryBudgetConfig &config = RetryBudgetConfig());

    bool TryConsume();
    void OnSuccess();
    double Tokens() const;

private:
    RetryBudgetConfig config_;
    mutable std::mutex mutex_;
    double tokens_;
};

class ConcurrencyLimiter {
public:
    explicit ConcurrencyLimiter(std::size_t limit);

    bool TryAcquire();
    void Release();
    std::size_t InFlight() const;
    std::size_t Limit() const { return limit_; }

private:
    const std::size_t limit_;
    std::atomic<std::size_t> in_flight_;
};

std::string StatusCodeName(RpcStatusCode status);
std::string FailureOriginName(FailureOrigin origin);
std::string CircuitStateName(CircuitState state);

} // namespace mprpc

#endif // MPRPC_RPCGOVERNANCE_H
