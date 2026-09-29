#include "rpcgovernance.h"

#include "Log/Logging.h"

#include <algorithm>
#include <cmath>
#include <exception>
#include <functional>
#include <set>

namespace mprpc {

bool ValidateMetadata(const Metadata &metadata, std::string *error)
{
    if (metadata.size() > kMaxMetadataEntries)
    {
        if (error) *error = "metadata entry count exceeds limit";
        return false;
    }
    std::size_t total = 0;
    for (const auto &entry : metadata)
    {
        if (entry.first.empty())
        {
            if (error) *error = "metadata key must not be empty";
            return false;
        }
        if (entry.first.size() > kMaxMetadataKeyBytes)
        {
            if (error) *error = "metadata key exceeds size limit";
            return false;
        }
        if (entry.second.size() > kMaxMetadataValueBytes)
        {
            if (error) *error = "metadata value exceeds size limit";
            return false;
        }
        if (total > kMaxMetadataTotalBytes -
                        entry.first.size() - entry.second.size())
        {
            if (error) *error = "metadata total size exceeds limit";
            return false;
        }
        total += entry.first.size() + entry.second.size();
    }
    return true;
}

InMemoryMetricsSink::InMemoryMetricsSink(
    std::size_t max_observations_per_metric)
    : max_observations_per_metric_(
          max_observations_per_metric == 0
              ? 1
              : max_observations_per_metric)
{
}

void InMemoryMetricsSink::Increment(const std::string &name, std::uint64_t value)
{
    std::lock_guard<std::mutex> lock(mutex_);
    counters_[name] += value;
}

void InMemoryMetricsSink::Observe(const std::string &name, double value)
{
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<double> &samples = observations_[name];
    if (samples.size() >= max_observations_per_metric_)
    {
        const std::size_t remove_count =
            std::max<std::size_t>(1, max_observations_per_metric_ / 10);
        samples.erase(samples.begin(),
                      samples.begin() +
                          static_cast<std::ptrdiff_t>(remove_count));
    }
    samples.push_back(value);
}

std::map<std::string, std::uint64_t> InMemoryMetricsSink::Counters() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return counters_;
}

std::map<std::string, std::vector<double>> InMemoryMetricsSink::Observations() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return observations_;
}

void SafeMetricIncrement(MetricsSink *sink,
                         const std::string &name,
                         std::uint64_t value) noexcept
{
    if (sink == nullptr) return;
    try
    {
        sink->Increment(name, value);
    }
    catch (const std::exception &exception)
    {
        LOG_ERROR << "metrics Increment failed name=" << name
                  << " error=" << exception.what();
    }
    catch (...)
    {
        LOG_ERROR << "metrics Increment failed name=" << name
                  << " error=unknown";
    }
}

void SafeMetricObserve(MetricsSink *sink,
                       const std::string &name,
                       double value) noexcept
{
    if (sink == nullptr) return;
    try
    {
        sink->Observe(name, value);
    }
    catch (const std::exception &exception)
    {
        LOG_ERROR << "metrics Observe failed name=" << name
                  << " error=" << exception.what();
    }
    catch (...)
    {
        LOG_ERROR << "metrics Observe failed name=" << name
                  << " error=unknown";
    }
}

RoundRobinLoadBalancer::OutlierDetectionConfig::OutlierDetectionConfig()
    : consecutive_failures(3),
      base_ejection_time(std::chrono::milliseconds(5000)),
      max_ejection_time(std::chrono::milliseconds(60000)),
      max_ejection_percent(50)
{
}

RoundRobinLoadBalancer::RoundRobinLoadBalancer(
    const OutlierDetectionConfig &config)
    : next_(0), config_(config)
{
}

void RoundRobinLoadBalancer::Apply(const std::vector<ServiceInstance> &instances)
{
    std::lock_guard<std::mutex> lock(mutex_);
    instances_ = instances;
    std::set<std::string> current_keys;
    for (const ServiceInstance &instance : instances_)
        current_keys.insert(InstanceKey(instance));
    for (auto it = health_.begin(); it != health_.end();)
    {
        if (current_keys.count(it->first) == 0)
            it = health_.erase(it);
        else
            ++it;
    }
    if (instances_.empty())
    {
        next_ = 0;
    }
    else
    {
        next_ %= instances_.size();
    }
}

bool RoundRobinLoadBalancer::Pick(const RpcCallContext &,
                                  PickResult *result,
                                  std::string *error)
{
    if (result == nullptr)
    {
        if (error != nullptr) *error = "pick result is null";
        return false;
    }

    std::lock_guard<std::mutex> lock(mutex_);
    if (instances_.empty())
    {
        if (error != nullptr) *error = "no available service instances";
        return false;
    }

    const std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();
    for (std::size_t attempt = 0; attempt < instances_.size(); ++attempt)
    {
        const ServiceInstance selected = instances_[next_++ % instances_.size()];
        const std::string selected_key = InstanceKey(selected);
        EndpointHealth &health = health_[selected_key];
        if (health.ejected_until > now)
        {
            continue;
        }
        if (health.ejected_until != std::chrono::steady_clock::time_point::min())
        {
            if (health.half_open_probe) continue;
            health.half_open_probe = true;
        }

        result->instance = selected;
        result->on_complete = [this, selected_key](const AttemptResult &attempt_result) {
            RecordResult(selected_key, attempt_result);
        };
        return true;
    }

    if (error != nullptr) *error = "all service instances are temporarily ejected";
    return false;
}

std::string RoundRobinLoadBalancer::InstanceKey(
    const ServiceInstance &instance) const
{
    return instance.id.empty() ? instance.endpoint : instance.id;
}

bool RoundRobinLoadBalancer::CountsAsOutlierFailure(
    const AttemptResult &result) const
{
    switch (result.origin)
    {
    case FailureOrigin::kLocalConnect:
    case FailureOrigin::kLocalReset:
    case FailureOrigin::kLocalTimeout:
    case FailureOrigin::kProtocol:
        return true;
    default:
        return false;
    }
}

void RoundRobinLoadBalancer::RecordResult(
    const std::string &instance_key,
    const AttemptResult &result)
{
    std::lock_guard<std::mutex> lock(mutex_);
    const auto found = health_.find(instance_key);
    if (found == health_.end()) return;
    EndpointHealth &health = found->second;
    if (result.status == RPC_STATUS_OK)
    {
        health = EndpointHealth();
        return;
    }
    if (!CountsAsOutlierFailure(result))
    {
        // A remote application/overload response proves that the endpoint is
        // reachable. Keeping the old ejection marker would otherwise leave it
        // in single-probe mode forever.
        health = EndpointHealth();
        return;
    }

    const bool failed_half_open =
        health.ejected_until != std::chrono::steady_clock::time_point::min();
    ++health.consecutive_failures;
    if (!failed_half_open &&
        health.consecutive_failures < config_.consecutive_failures)
    {
        return;
    }

    std::size_t currently_ejected = 0;
    const std::chrono::steady_clock::time_point now =
        std::chrono::steady_clock::now();
    for (const auto &entry : health_)
        if (entry.second.ejected_until > now) ++currently_ejected;
    std::size_t maximum_ejected =
        instances_.size() * config_.max_ejection_percent / 100U;
    if (instances_.size() > 1 && config_.max_ejection_percent > 0)
        maximum_ejected = std::max<std::size_t>(1, maximum_ejected);
    if (!failed_half_open && currently_ejected >= maximum_ejected)
    {
        health.consecutive_failures = 0;
        health.half_open_probe = false;
        return;
    }

    ++health.ejection_count;
    const unsigned int exponent = std::min(health.ejection_count - 1U, 10U);
    const long long base = config_.base_ejection_time.count();
    const long long maximum = config_.max_ejection_time.count();
    long long duration = std::min(maximum, base * (1LL << exponent));
    const std::size_t hash = std::hash<std::string>()(instance_key);
    const int jitter_percent = static_cast<int>(hash % 41U) - 20;
    duration = std::max<long long>(
        1, duration + duration * jitter_percent / 100);
    health.ejected_until = now + std::chrono::milliseconds(duration);
    health.consecutive_failures = 0;
    health.half_open_probe = false;
}

CircuitBreakerConfig::CircuitBreakerConfig()
    : window_size(100),
      minimum_requests(20),
      failure_rate_threshold(0.5),
      open_duration(std::chrono::milliseconds(5000)),
      max_open_duration(std::chrono::milliseconds(60000)),
      half_open_max_calls(2)
{
}

CircuitBreaker::CircuitBreaker(const CircuitBreakerConfig &config)
    : config_(config),
      state_(CircuitState::kClosed),
      failure_count_(0),
      open_count_(0),
      open_until_(std::chrono::steady_clock::time_point::min()),
      half_open_in_flight_(0),
      half_open_successes_(0)
{
    if (config_.window_size == 0) config_.window_size = 1;
    if (config_.minimum_requests == 0) config_.minimum_requests = 1;
    config_.minimum_requests =
        std::min(config_.minimum_requests, config_.window_size);
    if (config_.failure_rate_threshold < 0.0)
        config_.failure_rate_threshold = 0.0;
    if (config_.failure_rate_threshold > 1.0)
        config_.failure_rate_threshold = 1.0;
    if (config_.half_open_max_calls == 0)
        config_.half_open_max_calls = 1;
}

bool CircuitBreaker::Allow(CircuitTransition *transition)
{
    if (transition) *transition = CircuitTransition::kNone;
    std::lock_guard<std::mutex> lock(mutex_);
    const std::chrono::steady_clock::time_point now =
        std::chrono::steady_clock::now();
    if (state_ == CircuitState::kOpen)
    {
        if (now < open_until_) return false;
        state_ = CircuitState::kHalfOpen;
        half_open_in_flight_ = 0;
        half_open_successes_ = 0;
        if (transition) *transition = CircuitTransition::kHalfOpened;
    }
    if (state_ == CircuitState::kHalfOpen)
    {
        if (half_open_in_flight_ >= config_.half_open_max_calls) return false;
        ++half_open_in_flight_;
    }
    return true;
}

CircuitTransition CircuitBreaker::Record(const AttemptResult &result)
{
    std::lock_guard<std::mutex> lock(mutex_);
    const bool sample = CountsAsSample(result);
    const bool failed = CountsAsFailure(result);
    if (state_ == CircuitState::kHalfOpen)
    {
        if (half_open_in_flight_ > 0) --half_open_in_flight_;
        if (!sample) return CircuitTransition::kNone;
        if (failed)
        {
            Open(std::chrono::steady_clock::now());
            return CircuitTransition::kOpened;
        }
        ++half_open_successes_;
        if (half_open_successes_ >= config_.half_open_max_calls)
        {
            state_ = CircuitState::kClosed;
            samples_.clear();
            failure_count_ = 0;
            open_count_ = 0;
            return CircuitTransition::kClosed;
        }
        return CircuitTransition::kNone;
    }
    if (state_ != CircuitState::kClosed || !sample)
        return CircuitTransition::kNone;

    samples_.push_back(failed);
    if (failed) ++failure_count_;
    while (samples_.size() > config_.window_size)
    {
        if (samples_.front()) --failure_count_;
        samples_.pop_front();
    }
    if (samples_.size() >= config_.minimum_requests)
    {
        const double failure_rate =
            static_cast<double>(failure_count_) /
            static_cast<double>(samples_.size());
        if (failure_rate >= config_.failure_rate_threshold)
        {
            Open(std::chrono::steady_clock::now());
            return CircuitTransition::kOpened;
        }
    }
    return CircuitTransition::kNone;
}

CircuitState CircuitBreaker::State() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return state_;
}

bool CircuitBreaker::CountsAsFailure(const AttemptResult &result) const
{
    if (!CountsAsSample(result)) return false;
    return result.status == RPC_STATUS_UNAVAILABLE ||
           result.status == RPC_STATUS_RESOURCE_EXHAUSTED ||
           result.status == RPC_STATUS_DEADLINE_EXCEEDED ||
           result.status == RPC_STATUS_INTERNAL ||
           result.status == RPC_STATUS_DATA_LOSS;
}

bool CircuitBreaker::CountsAsSample(const AttemptResult &result) const
{
    if (result.status == RPC_STATUS_OK) return true;
    switch (result.origin)
    {
    case FailureOrigin::kResolver:
    case FailureOrigin::kLocalConnect:
    case FailureOrigin::kLocalReset:
    case FailureOrigin::kLocalTimeout:
    case FailureOrigin::kProtocol:
    case FailureOrigin::kRemoteOverload:
    case FailureOrigin::kRemoteApplication:
        return true;
    default:
        return false;
    }
}

void CircuitBreaker::Open(std::chrono::steady_clock::time_point now)
{
    state_ = CircuitState::kOpen;
    ++open_count_;
    const unsigned int exponent = std::min(open_count_ - 1U, 10U);
    long long duration = config_.open_duration.count() * (1LL << exponent);
    duration = std::min<long long>(
        duration, static_cast<long long>(config_.max_open_duration.count()));
    open_until_ = now + std::chrono::milliseconds(std::max<long long>(1, duration));
    half_open_in_flight_ = 0;
    half_open_successes_ = 0;
}

RetryBudgetConfig::RetryBudgetConfig()
    : max_tokens(10.0), token_ratio(0.1), retry_threshold(0.5)
{
}

RetryBudget::RetryBudget(const RetryBudgetConfig &config)
    : config_(config), tokens_(config.max_tokens)
{
    if (config_.max_tokens <= 0.0) config_.max_tokens = 1.0;
    if (config_.token_ratio < 0.0) config_.token_ratio = 0.0;
    if (config_.retry_threshold < 0.0) config_.retry_threshold = 0.0;
    if (config_.retry_threshold > 1.0) config_.retry_threshold = 1.0;
    tokens_ = config_.max_tokens;
}

bool RetryBudget::TryConsume()
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (tokens_ <= config_.max_tokens * config_.retry_threshold)
        return false;
    tokens_ = std::max(0.0, tokens_ - 1.0);
    return true;
}

void RetryBudget::OnSuccess()
{
    std::lock_guard<std::mutex> lock(mutex_);
    tokens_ = std::min(config_.max_tokens, tokens_ + config_.token_ratio);
}

double RetryBudget::Tokens() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return tokens_;
}

ConcurrencyLimiter::ConcurrencyLimiter(std::size_t limit)
    : limit_(limit == 0 ? 1 : limit), in_flight_(0)
{
}

bool ConcurrencyLimiter::TryAcquire()
{
    std::size_t current = in_flight_.load();
    while (current < limit_)
    {
        if (in_flight_.compare_exchange_weak(current, current + 1))
            return true;
    }
    return false;
}

void ConcurrencyLimiter::Release()
{
    std::size_t current = in_flight_.load();
    while (current > 0 &&
           !in_flight_.compare_exchange_weak(current, current - 1))
    {
    }
}

std::size_t ConcurrencyLimiter::InFlight() const
{
    return in_flight_.load();
}

std::string StatusCodeName(RpcStatusCode status)
{
    switch (status)
    {
    case RPC_STATUS_OK: return "OK";
    case RPC_STATUS_CANCELLED: return "CANCELLED";
    case RPC_STATUS_UNKNOWN: return "UNKNOWN";
    case RPC_STATUS_INVALID_ARGUMENT: return "INVALID_ARGUMENT";
    case RPC_STATUS_DEADLINE_EXCEEDED: return "DEADLINE_EXCEEDED";
    case RPC_STATUS_NOT_FOUND: return "NOT_FOUND";
    case RPC_STATUS_ALREADY_EXISTS: return "ALREADY_EXISTS";
    case RPC_STATUS_PERMISSION_DENIED: return "PERMISSION_DENIED";
    case RPC_STATUS_RESOURCE_EXHAUSTED: return "RESOURCE_EXHAUSTED";
    case RPC_STATUS_FAILED_PRECONDITION: return "FAILED_PRECONDITION";
    case RPC_STATUS_ABORTED: return "ABORTED";
    case RPC_STATUS_OUT_OF_RANGE: return "OUT_OF_RANGE";
    case RPC_STATUS_UNIMPLEMENTED: return "UNIMPLEMENTED";
    case RPC_STATUS_INTERNAL: return "INTERNAL";
    case RPC_STATUS_UNAVAILABLE: return "UNAVAILABLE";
    case RPC_STATUS_DATA_LOSS: return "DATA_LOSS";
    case RPC_STATUS_UNAUTHENTICATED: return "UNAUTHENTICATED";
    default: return "UNKNOWN";
    }
}

std::string FailureOriginName(FailureOrigin origin)
{
    switch (origin)
    {
    case FailureOrigin::kNone: return "NONE";
    case FailureOrigin::kResolver: return "RESOLVER";
    case FailureOrigin::kLocalConnect: return "LOCAL_CONNECT";
    case FailureOrigin::kLocalReset: return "LOCAL_RESET";
    case FailureOrigin::kLocalTimeout: return "LOCAL_TIMEOUT";
    case FailureOrigin::kProtocol: return "PROTOCOL";
    case FailureOrigin::kRemoteOverload: return "REMOTE_OVERLOAD";
    case FailureOrigin::kRemoteApplication: return "REMOTE_APPLICATION";
    case FailureOrigin::kClient: return "CLIENT";
    default: return "UNKNOWN";
    }
}

std::string CircuitStateName(CircuitState state)
{
    switch (state)
    {
    case CircuitState::kClosed: return "CLOSED";
    case CircuitState::kOpen: return "OPEN";
    case CircuitState::kHalfOpen: return "HALF_OPEN";
    default: return "UNKNOWN";
    }
}

} // namespace mprpc
