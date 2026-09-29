#include "mprpcchannel.h"

#include "Log/Logging.h"
#include "clienttransport.h"
#include "mprpccontroller.h"
#include "rpcexecutor.h"
#include "rpcprotocol.h"
#include "zookeeperutil.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <exception>
#include <map>
#include <memory>
#include <mutex>
#include <thread>

MprpcChannelOptions::MprpcChannelOptions()
    : default_timeout(std::chrono::milliseconds(3000)),
      connect_timeout(std::chrono::milliseconds(2000)),
      max_in_flight_per_endpoint(1024),
      max_pending_send_bytes_per_endpoint(64U * 1024U * 1024U),
      executor_threads(std::max<std::size_t>(
          2, std::thread::hardware_concurrency() / 2)),
      executor_queue_capacity(8192),
      max_retries(2),
      metrics(new mprpc::NullMetricsSink()),
      credentials(new mprpc::InsecureTransportCredentials())
{
}

namespace {

bool FromProtoMetadata(
    const google::protobuf::RepeatedPtrField<mprpc::MetadataEntry> &entries,
    mprpc::Metadata *metadata,
    std::string *error)
{
    if (metadata == nullptr) return false;
    metadata->clear();
    if (static_cast<std::size_t>(entries.size()) >
        mprpc::kMaxMetadataEntries)
    {
        if (error) *error = "metadata entry count exceeds limit";
        return false;
    }
    for (const mprpc::MetadataEntry &entry : entries)
        (*metadata)[entry.key()] = entry.value();
    return mprpc::ValidateMetadata(*metadata, error);
}

void ToProtoMetadata(
    const mprpc::Metadata &metadata,
    google::protobuf::RepeatedPtrField<mprpc::MetadataEntry> *entries)
{
    for (const auto &entry : metadata)
    {
        mprpc::MetadataEntry *proto_entry = entries->Add();
        proto_entry->set_key(entry.first);
        proto_entry->set_value(entry.second);
    }
}

struct BalancerState
{
    BalancerState(
        const std::shared_ptr<mprpc::LoadBalancer> &load_balancer,
        const mprpc::CircuitBreakerConfig &circuit_config,
        const mprpc::RetryBudgetConfig &retry_config)
        : balancer(load_balancer),
          breaker(circuit_config),
          retry_budget(retry_config),
          initialized(false)
    {
    }

    std::shared_ptr<mprpc::LoadBalancer> balancer;
    mprpc::CircuitBreaker breaker;
    mprpc::RetryBudget retry_budget;
    std::mutex initialize_mutex;
    std::condition_variable initialize_condition;
    bool initialized;
    std::string initialize_error;
};

} // namespace

struct MprpcChannel::Impl
    : public std::enable_shared_from_this<MprpcChannel::Impl>
{
    explicit Impl(const MprpcChannelOptions &channel_options)
        : options(channel_options),
          resolver(channel_options.resolver
                       ? channel_options.resolver
                       : std::shared_ptr<mprpc::Resolver>(
                             new mprpc::ZkServiceResolver())),
          metrics(channel_options.metrics
                      ? channel_options.metrics
                      : std::shared_ptr<mprpc::MetricsSink>(
                            new mprpc::NullMetricsSink())),
          executor(new mprpc::RpcExecutor(
              channel_options.executor_threads == 0
                  ? 2
                  : channel_options.executor_threads,
              channel_options.executor_queue_capacity == 0
                  ? 8192
                  : channel_options.executor_queue_capacity,
              "mprpc-client")),
          transports(
              channel_options.max_in_flight_per_endpoint,
              channel_options.max_pending_send_bytes_per_endpoint,
              channel_options.connect_timeout,
              channel_options.credentials
                  ? channel_options.credentials
                  : std::shared_ptr<mprpc::TransportCredentials>(
                        new mprpc::InsecureTransportCredentials()),
              metrics),
          next_request_id(1),
          legacy_load_balancer_claimed(false)
    {
    }

    MprpcChannelOptions options;
    std::shared_ptr<mprpc::Resolver> resolver;
    std::shared_ptr<mprpc::MetricsSink> metrics;
    std::shared_ptr<mprpc::RpcExecutor> executor;
    mprpc::ClientTransportManager transports;
    std::atomic<std::uint64_t> next_request_id;
    std::mutex mutex;
    std::map<std::string, std::shared_ptr<BalancerState>> balancers;
    std::vector<std::shared_ptr<mprpc::ClientInterceptor>> interceptors;
    bool legacy_load_balancer_claimed;

    bool Dispatch(const std::function<void()> &task)
    {
        try
        {
            if (executor->Submit(task)) return true;
        }
        catch (const std::exception &exception)
        {
            LOG_ERROR << "client executor submission failed: "
                      << exception.what();
        }
        catch (...)
        {
            LOG_ERROR << "client executor submission failed: unknown";
        }
        mprpc::SafeMetricIncrement(
            metrics.get(), "rpc.client.executor_saturated");
        return false;
    }

    std::shared_ptr<mprpc::LoadBalancer> NewLoadBalancer()
    {
        if (options.load_balancer_factory)
        {
            const std::shared_ptr<mprpc::LoadBalancer> created =
                options.load_balancer_factory();
            if (created) return created;
        }
        if (options.load_balancer && !legacy_load_balancer_claimed)
        {
            legacy_load_balancer_claimed = true;
            return options.load_balancer;
        }
        if (options.load_balancer && legacy_load_balancer_claimed)
        {
            LOG_ERROR << "one LoadBalancer instance cannot be shared across "
                         "multiple services; using a per-service RoundRobin";
        }
        return std::shared_ptr<mprpc::LoadBalancer>(
            new mprpc::RoundRobinLoadBalancer());
    }

    std::shared_ptr<BalancerState> BalancerFor(const std::string &service,
                                               std::string *error)
    {
        std::shared_ptr<BalancerState> state;
        bool initialize = false;
        {
            std::lock_guard<std::mutex> lock(mutex);
            const auto found = balancers.find(service);
            if (found != balancers.end())
            {
                state = found->second;
            }
            else
            {
                state.reset(new BalancerState(
                    NewLoadBalancer(),
                    options.circuit_breaker,
                    options.retry_budget));
                balancers[service] = state;
                initialize = true;
            }
        }

        if (initialize)
        {
            std::string resolve_error;
            std::vector<mprpc::ServiceInstance> instances;
            try
            {
                instances = resolver->Resolve(service, &resolve_error);
                state->balancer->Apply(instances);
                transports.UpdateServiceInstances(service, instances);
            }
            catch (const std::exception &exception)
            {
                resolve_error =
                    std::string("resolver initialization exception: ") +
                    exception.what();
            }
            catch (...)
            {
                resolve_error = "unknown resolver initialization exception";
            }

            {
                std::lock_guard<std::mutex> lock(state->initialize_mutex);
                state->initialize_error = resolve_error;
                state->initialized = true;
            }
            state->initialize_condition.notify_all();

            const std::weak_ptr<Impl> weak_impl = shared_from_this();
            const std::weak_ptr<BalancerState> weak_state(state);
            try
            {
                resolver->Watch(
                    service,
                    [weak_impl, weak_state, service](
                        const std::vector<mprpc::ServiceInstance> &updated) {
                        const std::shared_ptr<Impl> implementation =
                            weak_impl.lock();
                        const std::shared_ptr<BalancerState> current =
                            weak_state.lock();
                        if (!implementation || !current) return;
                        try
                        {
                            current->balancer->Apply(updated);
                            implementation->transports.UpdateServiceInstances(
                                service, updated);
                            {
                                std::lock_guard<std::mutex> initialize_lock(
                                    current->initialize_mutex);
                                current->initialize_error.clear();
                            }
                            mprpc::SafeMetricIncrement(
                                implementation->metrics.get(),
                                "rpc.client.resolver_updates");
                        }
                        catch (const std::exception &exception)
                        {
                            LOG_ERROR << "resolver update failed service="
                                      << service
                                      << " error=" << exception.what();
                        }
                        catch (...)
                        {
                            LOG_ERROR << "resolver update failed service="
                                      << service << " error=unknown";
                        }
                    });
            }
            catch (const std::exception &exception)
            {
                LOG_ERROR << "resolver Watch failed service=" << service
                          << " error=" << exception.what();
            }
            catch (...)
            {
                LOG_ERROR << "resolver Watch failed service=" << service
                          << " error=unknown";
            }
        }
        else
        {
            std::unique_lock<std::mutex> lock(state->initialize_mutex);
            state->initialize_condition.wait(lock, [state] {
                return state->initialized;
            });
        }
        if (error)
        {
            std::lock_guard<std::mutex> lock(state->initialize_mutex);
            *error = state->initialize_error;
        }
        return state;
    }
};

namespace {

class ClientCall : public std::enable_shared_from_this<ClientCall>
{
public:
    ClientCall(
        const std::shared_ptr<MprpcChannel::Impl> &implementation,
        const google::protobuf::MethodDescriptor *method_descriptor,
        google::protobuf::RpcController *rpc_controller,
        const google::protobuf::Message *rpc_request,
        google::protobuf::Message *rpc_response,
        google::protobuf::Closure *completion)
        : impl_(implementation),
          method_(method_descriptor),
          controller_(rpc_controller),
          request_(rpc_request),
          response_(rpc_response),
          done_(completion),
          request_id_(implementation->next_request_id.fetch_add(1)),
          attempts_(0),
          completion_started_(false),
          finished_(false),
          synchronous_(completion == nullptr),
          idempotent_(false),
          status_(mprpc::RPC_STATUS_UNKNOWN),
          queued_at_(std::chrono::steady_clock::now())
    {
    }

    void Start()
    {
        try
        {
            StartInternal();
        }
        catch (const std::exception &exception)
        {
            Finish(mprpc::RPC_STATUS_INTERNAL,
                   std::string("client call exception: ") + exception.what());
        }
        catch (...)
        {
            Finish(mprpc::RPC_STATUS_INTERNAL,
                   "unknown client call exception");
        }
    }

    void Reject(mprpc::RpcStatusCode status, const std::string &message)
    {
        Finish(status, message);
    }

    void Wait()
    {
        std::unique_lock<std::mutex> lock(wait_mutex_);
        wait_condition_.wait(lock, [this] { return finished_.load(); });
    }

private:
    void StartInternal()
    {
        if (method_ == nullptr ||
            controller_ == nullptr ||
            request_ == nullptr ||
            response_ == nullptr)
        {
            Finish(mprpc::RPC_STATUS_INVALID_ARGUMENT,
                   "CallMethod received a null argument");
            return;
        }
        service_ = method_->service()->name();
        method_name_ = method_->name();

        MprpcController *mprpc_controller =
            dynamic_cast<MprpcController *>(controller_);
        if (mprpc_controller)
        {
            mprpc_controller->BeginCall();
            timeout_ = mprpc_controller->Timeout();
            metadata_ = mprpc_controller->RequestMetadata();
            idempotent_ = mprpc_controller->IsIdempotent();
        }
        else
        {
            timeout_ = impl_->options.default_timeout;
        }
        deadline_ = queued_at_ + timeout_;
        metadata_["x-mprpc-request-id"] = std::to_string(request_id_);
        if (metadata_.count("x-trace-id") == 0)
            metadata_["x-trace-id"] = std::to_string(request_id_);

        context_.request_id = request_id_;
        context_.service = service_;
        context_.method = method_name_;
        context_.metadata = metadata_;
        context_.started_at = queued_at_;

        {
            std::lock_guard<std::mutex> lock(impl_->mutex);
            interceptors_ = impl_->interceptors;
        }
        for (const std::shared_ptr<mprpc::ClientInterceptor> &interceptor :
             interceptors_)
        {
            std::string error;
            if (interceptor &&
                !interceptor->BeforeCall(&context_, &error))
            {
                Finish(mprpc::RPC_STATUS_PERMISSION_DENIED,
                       error.empty()
                           ? "client interceptor rejected call"
                           : error);
                return;
            }
        }
        // Interceptors are allowed to inject authentication and trace
        // metadata. The previous implementation encoded the stale copy.
        metadata_ = context_.metadata;
        std::string metadata_error;
        if (!mprpc::ValidateMetadata(metadata_, &metadata_error))
        {
            Finish(mprpc::RPC_STATUS_INVALID_ARGUMENT, metadata_error);
            return;
        }

        if (!request_->SerializeToString(&request_body_))
        {
            Finish(mprpc::RPC_STATUS_INTERNAL,
                   "failed to serialize request body");
            return;
        }
        mprpc::SafeMetricIncrement(
            impl_->metrics.get(), "rpc.client.started");
        AttemptSafely();
    }

    void AttemptSafely()
    {
        try
        {
            Attempt();
        }
        catch (const std::exception &exception)
        {
            Finish(mprpc::RPC_STATUS_INTERNAL,
                   std::string("client attempt exception: ") +
                       exception.what());
        }
        catch (...)
        {
            Finish(mprpc::RPC_STATUS_INTERNAL,
                   "unknown client attempt exception");
        }
    }

    void RecordTransition(mprpc::CircuitTransition transition)
    {
        switch (transition)
        {
        case mprpc::CircuitTransition::kOpened:
            mprpc::SafeMetricIncrement(
                impl_->metrics.get(), "rpc.client.circuit_opened");
            break;
        case mprpc::CircuitTransition::kHalfOpened:
            mprpc::SafeMetricIncrement(
                impl_->metrics.get(), "rpc.client.circuit_half_opened");
            break;
        case mprpc::CircuitTransition::kClosed:
            mprpc::SafeMetricIncrement(
                impl_->metrics.get(), "rpc.client.circuit_closed");
            break;
        default:
            break;
        }
    }

    void RecordAttempt(
        const std::shared_ptr<BalancerState> &state,
        const mprpc::AttemptResult &result,
        const std::function<void(const mprpc::AttemptResult &)> &pick_done)
    {
        if (pick_done)
        {
            try
            {
                pick_done(result);
            }
            catch (const std::exception &exception)
            {
                LOG_ERROR << "load balancer completion callback failed: "
                          << exception.what();
            }
            catch (...)
            {
                LOG_ERROR << "load balancer completion callback failed";
            }
        }
        if (state)
        {
            RecordTransition(state->breaker.Record(result));
            if (result.status == mprpc::RPC_STATUS_OK)
                state->retry_budget.OnSuccess();
        }
    }

    void Attempt()
    {
        if (completion_started_ || finished_) return;
        if (controller_->IsCanceled())
        {
            Finish(mprpc::RPC_STATUS_CANCELLED, "RPC cancelled");
            return;
        }
        if (std::chrono::steady_clock::now() >= deadline_)
        {
            Finish(mprpc::RPC_STATUS_DEADLINE_EXCEEDED,
                   "RPC deadline exceeded");
            return;
        }
        ++attempts_;
        const std::chrono::steady_clock::time_point attempt_started =
            std::chrono::steady_clock::now();

        std::string error;
        const std::shared_ptr<BalancerState> state =
            impl_->BalancerFor(service_, &error);
        mprpc::CircuitTransition allow_transition =
            mprpc::CircuitTransition::kNone;
        if (!state->breaker.Allow(&allow_transition))
        {
            mprpc::SafeMetricIncrement(
                impl_->metrics.get(), "rpc.client.circuit_rejected");
            Finish(mprpc::RPC_STATUS_UNAVAILABLE,
                   "service circuit breaker is open");
            return;
        }
        RecordTransition(allow_transition);

        mprpc::PickResult pick;
        bool picked = false;
        if (error.empty())
        {
            try
            {
                picked = state->balancer->Pick(context_, &pick, &error);
            }
            catch (const std::exception &exception)
            {
                error = std::string("load balancer exception: ") +
                        exception.what();
            }
            catch (...)
            {
                error = "unknown load balancer exception";
            }
        }
        if (!error.empty() || !picked)
        {
            mprpc::AttemptResult result;
            result.status = mprpc::RPC_STATUS_UNAVAILABLE;
            result.origin = mprpc::FailureOrigin::kResolver;
            result.latency =
                std::chrono::duration_cast<std::chrono::microseconds>(
                    std::chrono::steady_clock::now() - attempt_started);
            HandleAttemptFailure(
                result,
                error.empty() ? "no available service instance" : error,
                state,
                std::function<void(const mprpc::AttemptResult &)>());
            return;
        }
        context_.endpoint = pick.instance.endpoint;

        mprpc::RequestHeader request_header;
        request_header.set_service_name(service_);
        request_header.set_method_name(method_name_);
        const auto remaining =
            std::chrono::duration_cast<std::chrono::milliseconds>(
                deadline_ - std::chrono::steady_clock::now());
        request_header.set_timeout_ms(static_cast<std::uint32_t>(
            std::max<std::int64_t>(1, remaining.count())));
        request_header.set_idempotent(idempotent_);
        ToProtoMetadata(metadata_, request_header.mutable_metadata());

        mprpc::RpcFrame frame;
        frame.type = mprpc::RpcFrameType::kRequest;
        frame.request_id = request_id_;
        if (!request_header.SerializeToString(&frame.header))
        {
            mprpc::AttemptResult result;
            result.status = mprpc::RPC_STATUS_INTERNAL;
            result.origin = mprpc::FailureOrigin::kClient;
            RecordAttempt(state, result, pick.on_complete);
            Finish(result.status, "failed to serialize request header");
            return;
        }
        frame.body = request_body_;
        mprpc::RpcFrameCodec codec;
        const std::string encoded = codec.Encode(frame, &error);
        if (encoded.empty())
        {
            mprpc::AttemptResult result;
            result.status = mprpc::RPC_STATUS_RESOURCE_EXHAUSTED;
            result.origin = mprpc::FailureOrigin::kClient;
            RecordAttempt(state, result, pick.on_complete);
            Finish(result.status, error);
            return;
        }

        const std::shared_ptr<mprpc::ClientTransport> transport =
            impl_->transports.Get(pick.instance.endpoint);
        if (!transport)
        {
            mprpc::AttemptResult result;
            result.status = mprpc::RPC_STATUS_UNAVAILABLE;
            result.origin = mprpc::FailureOrigin::kLocalConnect;
            HandleAttemptFailure(result,
                                 "transport manager is shutting down",
                                 state,
                                 pick.on_complete);
            return;
        }
        const std::shared_ptr<ClientCall> self = shared_from_this();
        const bool accepted = transport->StartCall(
            request_id_,
            encoded,
            deadline_,
            [self] { return self->controller_->IsCanceled(); },
            [self, state, pick, attempt_started](
                const mprpc::TransportResult &transport_result) {
                const std::chrono::microseconds elapsed =
                    std::chrono::duration_cast<std::chrono::microseconds>(
                        std::chrono::steady_clock::now() - attempt_started);
                const std::function<void()> completion_task =
                    [self, state, pick, transport_result, elapsed] {
                    self->OnTransportResult(
                        transport_result,
                        state,
                        pick.on_complete,
                        elapsed);
                };
                // Completion cannot be dropped. In the rare case where the
                // executor is saturated, finish the small state transition on
                // the I/O thread instead of creating an unbounded retry queue.
                if (!self->impl_->Dispatch(completion_task))
                    completion_task();
            },
            &error);
        if (!accepted)
        {
            mprpc::AttemptResult result;
            result.status = mprpc::RPC_STATUS_UNAVAILABLE;
            result.origin = mprpc::FailureOrigin::kLocalConnect;
            if (error == "maximum in-flight requests reached" ||
                error == "maximum pending send bytes reached")
            {
                result.status = mprpc::RPC_STATUS_RESOURCE_EXHAUSTED;
                result.origin = mprpc::FailureOrigin::kClient;
            }
            else if (error == "deadline already exceeded")
            {
                result.status = mprpc::RPC_STATUS_DEADLINE_EXCEEDED;
                result.origin = mprpc::FailureOrigin::kLocalTimeout;
            }
            result.latency =
                std::chrono::duration_cast<std::chrono::microseconds>(
                    std::chrono::steady_clock::now() - attempt_started);
            HandleAttemptFailure(
                result,
                error.empty() ? "transport rejected call" : error,
                state,
                pick.on_complete);
        }
    }

    void OnTransportResult(
        const mprpc::TransportResult &transport_result,
        const std::shared_ptr<BalancerState> &state,
        const std::function<void(const mprpc::AttemptResult &)> &pick_done,
        std::chrono::microseconds elapsed)
    {
        if (finished_) return;
        if (transport_result.status != mprpc::RPC_STATUS_OK)
        {
            mprpc::AttemptResult result;
            result.status = transport_result.status;
            result.origin = transport_result.origin;
            result.latency = elapsed;
            result.bytes_sent = transport_result.bytes_sent;
            result.response_committed = transport_result.bytes_received;
            HandleAttemptFailure(
                result,
                transport_result.message,
                state,
                pick_done);
            return;
        }

        mprpc::ResponseHeader response_header;
        if (!response_header.ParseFromString(transport_result.frame.header))
        {
            mprpc::AttemptResult result;
            result.status = mprpc::RPC_STATUS_INTERNAL;
            result.origin = mprpc::FailureOrigin::kProtocol;
            result.latency = elapsed;
            result.bytes_sent = true;
            result.response_committed = true;
            RecordAttempt(state, result, pick_done);
            Finish(result.status, "failed to parse response header");
            return;
        }
        if (!mprpc::RpcStatusCode_IsValid(
                static_cast<int>(response_header.status_code())))
        {
            mprpc::AttemptResult result;
            result.status = mprpc::RPC_STATUS_INTERNAL;
            result.origin = mprpc::FailureOrigin::kProtocol;
            result.latency = elapsed;
            result.bytes_sent = true;
            result.response_committed = true;
            RecordAttempt(state, result, pick_done);
            Finish(result.status, "response contains an unknown status code");
            return;
        }
        mprpc::Metadata response_metadata;
        std::string metadata_error;
        if (!FromProtoMetadata(response_header.metadata(),
                               &response_metadata,
                               &metadata_error))
        {
            mprpc::AttemptResult result;
            result.status = mprpc::RPC_STATUS_INTERNAL;
            result.origin = mprpc::FailureOrigin::kProtocol;
            result.latency = elapsed;
            result.bytes_sent = true;
            result.response_committed = true;
            RecordAttempt(state, result, pick_done);
            Finish(result.status,
                   "invalid response metadata: " + metadata_error);
            return;
        }
        MprpcController *mprpc_controller =
            dynamic_cast<MprpcController *>(controller_);
        if (mprpc_controller)
            mprpc_controller->SetResponseMetadata(response_metadata);

        if (response_header.status_code() != mprpc::RPC_STATUS_OK)
        {
            mprpc::AttemptResult result;
            result.status = response_header.status_code();
            result.origin =
                result.status == mprpc::RPC_STATUS_UNAVAILABLE ||
                        result.status == mprpc::RPC_STATUS_RESOURCE_EXHAUSTED
                    ? mprpc::FailureOrigin::kRemoteOverload
                    : mprpc::FailureOrigin::kRemoteApplication;
            result.latency = elapsed;
            result.bytes_sent = true;
            result.response_committed = true;
            HandleAttemptFailure(
                result,
                response_header.status_message(),
                state,
                pick_done);
            return;
        }
        if (!response_->ParseFromString(transport_result.frame.body))
        {
            mprpc::AttemptResult result;
            result.status = mprpc::RPC_STATUS_INTERNAL;
            result.origin = mprpc::FailureOrigin::kProtocol;
            result.latency = elapsed;
            result.bytes_sent = true;
            result.response_committed = true;
            RecordAttempt(state, result, pick_done);
            Finish(result.status, "failed to parse response body");
            return;
        }
        mprpc::AttemptResult result;
        result.status = mprpc::RPC_STATUS_OK;
        result.origin = mprpc::FailureOrigin::kNone;
        result.latency = elapsed;
        result.bytes_sent = true;
        result.response_committed = true;
        RecordAttempt(state, result, pick_done);
        Finish(mprpc::RPC_STATUS_OK, std::string());
    }

    void HandleAttemptFailure(
        const mprpc::AttemptResult &result,
        const std::string &message,
        const std::shared_ptr<BalancerState> &state,
        const std::function<void(const mprpc::AttemptResult &)> &pick_done)
    {
        RecordAttempt(state, result, pick_done);
        const bool retryable =
            result.status == mprpc::RPC_STATUS_UNAVAILABLE &&
            idempotent_ &&
            attempts_ <= impl_->options.max_retries &&
            std::chrono::steady_clock::now() < deadline_;
        if (!retryable)
        {
            Finish(result.status, message);
            return;
        }
        if (!state->retry_budget.TryConsume())
        {
            mprpc::SafeMetricIncrement(
                impl_->metrics.get(), "rpc.client.retry_budget_exhausted");
            Finish(result.status, message + " (retry budget exhausted)");
            return;
        }

        mprpc::SafeMetricIncrement(
            impl_->metrics.get(), "rpc.client.retries");
        const unsigned int capped = std::min(attempts_, 6U);
        const unsigned int maximum_delay = 25U * (1U << capped);
        const std::uint64_t mixed =
            request_id_ * 11400714819323198485ULL +
            static_cast<std::uint64_t>(attempts_) * 0x9e3779b97f4a7c15ULL;
        const std::chrono::milliseconds delay(
            1U + static_cast<unsigned int>(mixed % maximum_delay));
        if (std::chrono::steady_clock::now() + delay >= deadline_)
        {
            Finish(mprpc::RPC_STATUS_DEADLINE_EXCEEDED,
                   "RPC deadline budget cannot accommodate retry");
            return;
        }
        const std::shared_ptr<ClientCall> self = shared_from_this();
        const TimerId retry_timer = impl_->transports.RunAfter(delay, [self] {
            if (!self->impl_->Dispatch([self] { self->AttemptSafely(); }))
            {
                self->Finish(
                    mprpc::RPC_STATUS_RESOURCE_EXHAUSTED,
                    "client executor queue is full before retry");
            }
        });
        if (!retry_timer.valid())
        {
            Finish(mprpc::RPC_STATUS_UNAVAILABLE,
                   "client transport stopped before retry could be scheduled");
        }
    }

    void Finish(mprpc::RpcStatusCode status, const std::string &message)
    {
        bool expected = false;
        if (!completion_started_.compare_exchange_strong(expected, true))
            return;
        status_ = status;
        message_ = message;

        MprpcController *mprpc_controller =
            dynamic_cast<MprpcController *>(controller_);
        try
        {
            if (mprpc_controller)
                mprpc_controller->SetStatus(status, message);
            else if (controller_ && status != mprpc::RPC_STATUS_OK)
                controller_->SetFailed(
                    mprpc::StatusCodeName(status) + ": " + message);
        }
        catch (const std::exception &exception)
        {
            LOG_ERROR << "RPC controller completion failed: "
                      << exception.what();
        }
        catch (...)
        {
            LOG_ERROR << "RPC controller completion failed with unknown exception";
        }

        for (auto it = interceptors_.rbegin();
             it != interceptors_.rend();
             ++it)
        {
            if (!*it) continue;
            try
            {
                (*it)->AfterCall(context_, status, message);
            }
            catch (const std::exception &exception)
            {
                LOG_ERROR << "client interceptor AfterCall failed: "
                          << exception.what();
            }
            catch (...)
            {
                LOG_ERROR << "client interceptor AfterCall failed";
            }
        }

        const double latency_ms = static_cast<double>(
            std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() -
                context_.started_at).count()) /
            1000.0;
        mprpc::SafeMetricIncrement(
            impl_->metrics.get(),
            status == mprpc::RPC_STATUS_OK
                ? "rpc.client.succeeded"
                : "rpc.client.failed");
        mprpc::SafeMetricObserve(
            impl_->metrics.get(), "rpc.client.latency_ms", latency_ms);
        LOG_INFO << "rpc client completed request_id=" << request_id_
                 << " service=" << service_
                 << " method=" << method_name_
                 << " endpoint=" << context_.endpoint
                 << " status=" << mprpc::StatusCodeName(status)
                 << " attempts=" << attempts_
                 << " latency_ms=" << latency_ms;

        finished_ = true;
        wait_condition_.notify_all();
        if (!synchronous_ && done_)
        {
            try
            {
                done_->Run();
            }
            catch (const std::exception &exception)
            {
                LOG_ERROR << "client completion callback failed: "
                          << exception.what();
            }
            catch (...)
            {
                LOG_ERROR << "client completion callback failed";
            }
        }
    }

    std::shared_ptr<MprpcChannel::Impl> impl_;
    const google::protobuf::MethodDescriptor *method_;
    google::protobuf::RpcController *controller_;
    const google::protobuf::Message *request_;
    google::protobuf::Message *response_;
    google::protobuf::Closure *done_;
    std::uint64_t request_id_;
    unsigned int attempts_;
    std::atomic_bool completion_started_;
    std::atomic_bool finished_;
    bool synchronous_;
    bool idempotent_;
    std::string service_;
    std::string method_name_;
    std::string request_body_;
    mprpc::Metadata metadata_;
    std::chrono::milliseconds timeout_;
    std::chrono::steady_clock::time_point deadline_;
    mprpc::RpcCallContext context_;
    std::vector<std::shared_ptr<mprpc::ClientInterceptor>> interceptors_;
    mprpc::RpcStatusCode status_;
    std::string message_;
    std::mutex wait_mutex_;
    std::condition_variable wait_condition_;
    std::chrono::steady_clock::time_point queued_at_;
};

} // namespace

MprpcChannel::MprpcChannel()
    : impl_(new Impl(MprpcChannelOptions()))
{
}

MprpcChannel::MprpcChannel(const MprpcChannelOptions &options)
    : impl_(new Impl(options))
{
}

MprpcChannel::~MprpcChannel()
{
}

void MprpcChannel::CallMethod(
    const google::protobuf::MethodDescriptor *method,
    google::protobuf::RpcController *controller,
    const google::protobuf::Message *request,
    google::protobuf::Message *response,
    google::protobuf::Closure *done)
{
    const std::shared_ptr<ClientCall> call(
        new ClientCall(impl_, method, controller, request, response, done));
    if (!impl_->Dispatch([call] { call->Start(); }))
    {
        call->Reject(
            mprpc::RPC_STATUS_RESOURCE_EXHAUSTED,
            "client executor queue is full");
    }
    if (done == nullptr) call->Wait();
}

void MprpcChannel::AddInterceptor(
    const std::shared_ptr<mprpc::ClientInterceptor> &interceptor)
{
    if (!interceptor) return;
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->interceptors.push_back(interceptor);
}
