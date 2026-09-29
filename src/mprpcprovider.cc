#include "mprpcprovider.h"

#include "Log/Logging.h"
#include "TcpConnection.h"
#include "mprpcapplication.h"
#include "zookeeperutil.h"

#include <algorithm>
#include <cstdlib>
#include <cstdint>
#include <exception>
#include <stdexcept>
#include <thread>
#include <utility>
#include <unistd.h>

namespace {

class FunctionClosure;

class ScopeExit
{
public:
    explicit ScopeExit(const std::function<void()> &function)
        : function_(function) {}

    ~ScopeExit()
    {
        if (!function_) return;
        try
        {
            function_();
        }
        catch (...)
        {
            // Destructors must not throw. The cleanup functions used here are
            // idempotent and are not expected to fail.
        }
    }

private:
    std::function<void()> function_;
};

class CompletionState
{
public:
    explicit CompletionState(const std::function<void()> &function)
        : completed_(false), function_(function) {}

    void Attach(const std::shared_ptr<FunctionClosure> &closure)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        closure_ = closure;
    }

    void Complete();
    void Detach();

private:
    std::mutex mutex_;
    bool completed_;
    std::function<void()> function_;
    std::shared_ptr<FunctionClosure> closure_;
};

class FunctionClosure : public google::protobuf::Closure
{
public:
    explicit FunctionClosure(const std::shared_ptr<CompletionState> &completion)
        : completion_(completion) {}

    void Run() override
    {
        const std::shared_ptr<CompletionState> completion = std::move(completion_);
        if (completion)
        {
            completion->Complete();
            completion->Detach();
        }
    }

private:
    std::shared_ptr<CompletionState> completion_;
};

void CompletionState::Complete()
{
    std::function<void()> function;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (completed_) return;
        completed_ = true;
        function.swap(function_);
    }
    if (!function) return;
    try
    {
        function();
    }
    catch (const std::exception &exception)
    {
        LOG_ERROR << "RPC completion function failed: "
                  << exception.what();
    }
    catch (...)
    {
        LOG_ERROR << "RPC completion function failed: unknown";
    }
}

void CompletionState::Detach()
{
    std::shared_ptr<FunctionClosure> closure;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        closure.swap(closure_);
    }
    // This may delete FunctionClosure while Run() is returning. Run() does not
    // touch its members after calling Detach().
    closure.reset();
}

bool MetadataFromRequest(const mprpc::RequestHeader &header,
                         mprpc::Metadata *metadata,
                         std::string *error)
{
    if (metadata == nullptr) return false;
    metadata->clear();
    if (static_cast<std::size_t>(header.metadata_size()) >
        mprpc::kMaxMetadataEntries)
    {
        if (error) *error = "metadata entry count exceeds limit";
        return false;
    }
    for (const mprpc::MetadataEntry &entry : header.metadata())
        (*metadata)[entry.key()] = entry.value();
    return mprpc::ValidateMetadata(*metadata, error);
}

std::string MakeInstanceId(const std::string &endpoint)
{
    std::string id = endpoint + "-" + std::to_string(static_cast<long long>(::getpid()));
    std::replace_if(id.begin(), id.end(), [](char value) {
        return value == '/' || value == ':' || value == '.';
    }, '_');
    return id;
}

std::size_t PositiveConfigValue(const std::string &key,
                                std::size_t fallback)
{
    const std::string value =
        MprpcApplication::GetInstance().GetConfig().Load(key);
    if (value.empty()) return fallback;
    char *end = nullptr;
    const unsigned long long parsed =
        std::strtoull(value.c_str(), &end, 10);
    if (end == nullptr || *end != '\0' || parsed == 0)
        return fallback;
    return static_cast<std::size_t>(parsed);
}

} // namespace

RpcProvider::RpcProvider()
    : accepting_(false),
      in_flight_(0),
      configured_max_in_flight_(4096),
      configured_worker_threads_(
          std::max<std::size_t>(4, std::thread::hardware_concurrency())),
      configured_worker_queue_capacity_(4096),
      runtime_limits_explicit_(false),
      metrics_(new mprpc::NullMetricsSink())
{
}

RpcProvider::~RpcProvider()
{
    if (accepting_) Stop(std::chrono::milliseconds(0));
}

void RpcProvider::NotifyService(google::protobuf::Service *service)
{
    if (service == nullptr) return;
    ServiceInfo service_info;
    service_info.service = service;
    const google::protobuf::ServiceDescriptor *descriptor = service->GetDescriptor();
    for (int i = 0; i < descriptor->method_count(); ++i)
    {
        const google::protobuf::MethodDescriptor *method = descriptor->method(i);
        service_info.methods[method->name()] = method;
    }
    services_[descriptor->name()] = service_info;
}

void RpcProvider::AddInterceptor(
    const std::shared_ptr<mprpc::ServerInterceptor> &interceptor)
{
    if (!interceptor) return;
    std::lock_guard<std::mutex> lock(interceptor_mutex_);
    interceptors_.push_back(interceptor);
}

void RpcProvider::SetMetricsSink(const std::shared_ptr<mprpc::MetricsSink> &metrics)
{
    if (metrics) metrics_ = metrics;
}

void RpcProvider::SetRegistry(
    const std::shared_ptr<mprpc::Registry> &registry)
{
    if (accepting_)
        throw std::logic_error("registry must be set before Run");
    if (!registry)
        throw std::invalid_argument("registry must not be null");
    registry_ = registry;
}

void RpcProvider::SetRuntimeLimits(std::size_t max_in_flight,
                                   std::size_t worker_threads,
                                   std::size_t worker_queue_capacity)
{
    if (accepting_)
        throw std::logic_error("runtime limits must be set before Run");
    configured_max_in_flight_ = std::max<std::size_t>(1, max_in_flight);
    configured_worker_threads_ = std::max<std::size_t>(1, worker_threads);
    configured_worker_queue_capacity_ =
        std::max<std::size_t>(1, worker_queue_capacity);
    runtime_limits_explicit_ = true;
}

void RpcProvider::Run()
{
    const std::string ip = MprpcApplication::GetInstance().GetConfig().Load("rpcserverip");
    const std::string port_text = MprpcApplication::GetInstance().GetConfig().Load("rpcserverport");
    if (ip.empty() || port_text.empty())
        throw std::runtime_error("rpcserverip and rpcserverport must be configured");

    if (!runtime_limits_explicit_)
    {
        configured_max_in_flight_ = PositiveConfigValue(
            "rpcmaxinflight", configured_max_in_flight_);
        configured_worker_threads_ = PositiveConfigValue(
            "rpcworkerthreads", configured_worker_threads_);
        configured_worker_queue_capacity_ = PositiveConfigValue(
            "rpcworkerqueuesize", configured_worker_queue_capacity_);
    }
    admission_.reset(
        new mprpc::ConcurrencyLimiter(configured_max_in_flight_));
    executor_.reset(new mprpc::RpcExecutor(
        configured_worker_threads_,
        configured_worker_queue_capacity_,
        "mprpc-server"));

    char *port_end = nullptr;
    const long parsed_port = std::strtol(port_text.c_str(), &port_end, 10);
    if (port_end == nullptr || *port_end != '\0' ||
        parsed_port <= 0 || parsed_port > 65535)
        throw std::runtime_error("rpcserverport must be between 1 and 65535");
    const std::uint16_t port = static_cast<std::uint16_t>(parsed_port);
    const std::string endpoint = ip + ":" + port_text;
    server_.reset(new TcpServer(&loop_, InetAddress(port, ip), "RpcProvider"));
    server_->setConnectionCallback(
        std::bind(&RpcProvider::OnConnection, this, std::placeholders::_1));
    server_->setMessageCallback(
        std::bind(&RpcProvider::OnMessage, this, std::placeholders::_1,
                  std::placeholders::_2, std::placeholders::_3));
    const std::size_t io_threads = PositiveConfigValue("rpciothreads", 4);
    if (io_threads > 1024)
        throw std::runtime_error("rpciothreads must not exceed 1024");
    server_->setThreadNum(static_cast<int>(io_threads));
    server_->start();

    if (!registry_)
        registry_.reset(new mprpc::ZkRegistry());
    accepting_ = true;
    const std::string instance_id = MakeInstanceId(endpoint);
    const std::string configured_version =
        MprpcApplication::GetInstance().GetConfig().Load("rpcversion");
    const std::string configured_zone =
        MprpcApplication::GetInstance().GetConfig().Load("rpczone");
    for (const auto &entry : services_)
    {
        mprpc::ServiceInstance instance;
        instance.id = instance_id;
        instance.service = entry.first;
        instance.endpoint = endpoint;
        instance.version = configured_version.empty() ? "v2" : configured_version;
        instance.zone = configured_zone;
        instance.weight = 100;
        instance.metadata["protocol"] = "mprpc-v2";
        std::string error;
        bool registered = false;
        try
        {
            registered = registry_->Register(instance, &error);
        }
        catch (const std::exception &exception)
        {
            error = exception.what();
        }
        catch (...)
        {
            error = "unknown registry exception";
        }
        if (!registered)
        {
            accepting_ = false;
            server_->stop();
            for (const mprpc::ServiceInstance &previous :
                 registered_instances_)
            {
                try
                {
                    registry_->Unregister(previous);
                }
                catch (...)
                {
                    LOG_ERROR << "service cleanup unregister failed service="
                              << previous.service;
                }
            }
            registered_instances_.clear();
            throw std::runtime_error("service registration failed: " + error);
        }
        registered_instances_.push_back(instance);
    }

    LOG_INFO << "RpcProvider listening endpoint=" << endpoint
             << " services=" << services_.size();
    loop_.loop();
}

void RpcProvider::Stop(std::chrono::milliseconds grace)
{
    bool expected = true;
    if (!accepting_.compare_exchange_strong(expected, false)) return;

    if (registry_)
    {
        for (const mprpc::ServiceInstance &instance : registered_instances_)
        {
            try
            {
                registry_->Unregister(instance);
            }
            catch (const std::exception &exception)
            {
                LOG_ERROR << "service unregister failed service="
                          << instance.service
                          << " error=" << exception.what();
            }
            catch (...)
            {
                LOG_ERROR << "service unregister failed service="
                          << instance.service << " error=unknown";
            }
        }
        registered_instances_.clear();
    }
    if (server_) server_->stopAccepting();

    const std::chrono::steady_clock::time_point deadline =
        std::chrono::steady_clock::now() + grace;
    {
        std::unique_lock<std::mutex> lock(lifecycle_mutex_);
        drained_condition_.wait_until(lock, deadline, [this] {
            return in_flight_.load() == 0;
        });
    }
    if (in_flight_.load() != 0)
    {
        mprpc::SafeMetricIncrement(metrics_.get(), "rpc.server.grace_timeout");
        ForceFinishActiveCalls();
        std::unique_lock<std::mutex> lock(lifecycle_mutex_);
        drained_condition_.wait_for(lock, std::chrono::milliseconds(100), [this] {
            return in_flight_.load() == 0;
        });
    }
    if (server_) server_->closeAllConnections();
    if (executor_) executor_->Shutdown(false, false);
    loop_.quit();
}

void RpcProvider::ForceFinishActiveCalls()
{
    std::vector<ActiveCall> calls;
    {
        std::lock_guard<std::mutex> lock(active_mutex_);
        for (const auto &entry : active_calls_)
            calls.push_back(entry.second);
    }
    for (const ActiveCall &call : calls)
    {
        if (call.controller) call.controller->StartCancel();
        if (call.finish) call.finish();
    }
}

std::string RpcProvider::ActiveCallKey(const TcpConnectionPtr &conn,
                                       std::uint64_t request_id) const
{
    return conn->name() + ":" + std::to_string(request_id);
}

void RpcProvider::OnConnection(const TcpConnectionPtr &conn)
{
    if (conn->connected()) return;
    const std::string prefix = conn->name() + ":";
    std::vector<ActiveCall> calls;
    {
        std::lock_guard<std::mutex> lock(active_mutex_);
        for (const auto &entry : active_calls_)
        {
            if (entry.first.compare(0, prefix.size(), prefix) == 0)
                calls.push_back(entry.second);
        }
    }
    for (const ActiveCall &call : calls)
    {
        if (call.controller) call.controller->StartCancel();
        if (call.finish) call.finish();
    }
}

void RpcProvider::OnMessage(const TcpConnectionPtr &conn,
                            Buffer *buffer,
                            Timestamp)
{
    while (buffer->readableBytes() > 0)
    {
        mprpc::RpcFrame frame;
        std::size_t consumed = 0;
        std::string error;
        const mprpc::RpcDecodeResult result = codec_.DecodeOne(
            buffer->peek(), buffer->readableBytes(), &frame, &consumed, &error);
        if (result == mprpc::RpcDecodeResult::kNeedMore) return;
        if (result == mprpc::RpcDecodeResult::kError)
        {
            LOG_ERROR << "closing connection after protocol error peer="
                      << conn->peerAddress().toIpPort() << " error=" << error;
            conn->shutdown();
            return;
        }
        buffer->retrieve(consumed);

        if (frame.type == mprpc::RpcFrameType::kPing)
        {
            mprpc::RpcFrame pong;
            pong.type = mprpc::RpcFrameType::kPong;
            pong.request_id = frame.request_id;
            const std::string encoded = codec_.Encode(pong, &error);
            if (!encoded.empty()) conn->send(encoded);
            continue;
        }
        if (frame.type == mprpc::RpcFrameType::kPong) continue;
        if (frame.type == mprpc::RpcFrameType::kCancel)
        {
            ActiveCall call;
            bool found_call = false;
            {
                std::lock_guard<std::mutex> lock(active_mutex_);
                const auto found = active_calls_.find(ActiveCallKey(conn, frame.request_id));
                if (found != active_calls_.end())
                {
                    call = found->second;
                    found_call = true;
                }
            }
            if (found_call)
            {
                if (call.controller) call.controller->StartCancel();
                if (call.finish) call.finish();
            }
            continue;
        }
        if (frame.type != mprpc::RpcFrameType::kRequest)
        {
            SendStatus(conn, frame.request_id, mprpc::RPC_STATUS_INVALID_ARGUMENT,
                       "server expected a request frame");
            continue;
        }
        HandleRequest(conn, frame);
    }
}

void RpcProvider::HandleRequest(const TcpConnectionPtr &conn,
                                const mprpc::RpcFrame &frame)
{
    if (!accepting_)
    {
        SendStatus(conn, frame.request_id, mprpc::RPC_STATUS_UNAVAILABLE,
                   "server is draining");
        return;
    }

    if (frame.request_id == 0)
    {
        SendStatus(conn, frame.request_id,
                   mprpc::RPC_STATUS_INVALID_ARGUMENT,
                   "request id 0 is reserved for control frames");
        return;
    }

    mprpc::RequestHeader header;
    if (!header.ParseFromString(frame.header))
    {
        SendStatus(conn, frame.request_id, mprpc::RPC_STATUS_INVALID_ARGUMENT,
                   "invalid request header");
        return;
    }
    if (header.service_name().empty() ||
        header.service_name().size() > 256 ||
        header.method_name().empty() ||
        header.method_name().size() > 256)
    {
        SendStatus(conn, frame.request_id,
                   mprpc::RPC_STATUS_INVALID_ARGUMENT,
                   "invalid service or method name");
        return;
    }
    mprpc::Metadata metadata;
    std::string metadata_error;
    if (!MetadataFromRequest(header, &metadata, &metadata_error))
    {
        SendStatus(conn, frame.request_id,
                   mprpc::RPC_STATUS_INVALID_ARGUMENT,
                   "invalid request metadata: " + metadata_error);
        return;
    }
    const auto service = services_.find(header.service_name());
    if (service == services_.end())
    {
        SendStatus(conn, frame.request_id, mprpc::RPC_STATUS_NOT_FOUND,
                   "service not found: " + header.service_name());
        return;
    }
    const auto method = service->second.methods.find(header.method_name());
    if (method == service->second.methods.end())
    {
        SendStatus(conn, frame.request_id, mprpc::RPC_STATUS_NOT_FOUND,
                   "method not found: " + header.method_name());
        return;
    }

    const std::shared_ptr<google::protobuf::Message> request(
        service->second.service->GetRequestPrototype(method->second).New());
    if (!request->ParseFromString(frame.body))
    {
        SendStatus(conn, frame.request_id, mprpc::RPC_STATUS_INVALID_ARGUMENT,
                   "invalid request body");
        return;
    }
    const std::shared_ptr<google::protobuf::Message> response(
        service->second.service->GetResponsePrototype(method->second).New());
    const std::shared_ptr<MprpcController> controller(new MprpcController());
    controller->SetTimeout(std::chrono::milliseconds(
        header.timeout_ms() == 0 ? 1 : header.timeout_ms()));
    controller->BeginCall();
    for (const auto &entry : metadata)
        controller->SetRequestMetadata(entry.first, entry.second);

    mprpc::RpcCallContext context;
    context.request_id = frame.request_id;
    context.service = header.service_name();
    context.method = header.method_name();
    context.endpoint = conn->localAddress().toIpPort();
    context.metadata = metadata;
    context.started_at = std::chrono::steady_clock::now();

    std::vector<std::shared_ptr<mprpc::ServerInterceptor>> interceptors;
    {
        std::lock_guard<std::mutex> lock(interceptor_mutex_);
        interceptors = interceptors_;
    }
    for (const std::shared_ptr<mprpc::ServerInterceptor> &interceptor : interceptors)
    {
        std::string error;
        bool allowed = true;
        try
        {
            allowed = !interceptor || interceptor->BeforeCall(&context, &error);
        }
        catch (const std::exception &exception)
        {
            SendStatus(conn, frame.request_id, mprpc::RPC_STATUS_INTERNAL,
                       std::string("server interceptor exception: ") + exception.what());
            return;
        }
        catch (...)
        {
            SendStatus(conn, frame.request_id, mprpc::RPC_STATUS_INTERNAL,
                       "unknown server interceptor exception");
            return;
        }
        if (!allowed)
        {
            SendStatus(conn, frame.request_id, mprpc::RPC_STATUS_PERMISSION_DENIED,
                       error.empty() ? "server interceptor rejected call" : error);
            return;
        }
    }

    {
        std::lock_guard<std::mutex> lock(active_mutex_);
        if (active_calls_.count(ActiveCallKey(conn, frame.request_id)) != 0)
        {
            SendStatus(conn, frame.request_id,
                       mprpc::RPC_STATUS_ALREADY_EXISTS,
                       "duplicate in-flight request id");
            return;
        }
    }
    if (!admission_ || !admission_->TryAcquire())
    {
        mprpc::Metadata overload_metadata;
        overload_metadata["retry-after-ms"] = "50";
        SendStatus(conn,
                   frame.request_id,
                   mprpc::RPC_STATUS_RESOURCE_EXHAUSTED,
                   "server maximum in-flight requests reached",
                   std::string(),
                   overload_metadata);
        mprpc::SafeMetricIncrement(
            metrics_.get(), "rpc.server.overload_rejected");
        return;
    }

    std::shared_ptr<CompletionState> completion;
    std::shared_ptr<FunctionClosure> closure;
    TimerId deadline_timer;
    const std::uint32_t timeout_ms =
        header.timeout_ms() == 0 ? 1 : header.timeout_ms();
    bool duplicate_request_id = false;
    try
    {
        completion.reset(new CompletionState(
            [this, conn, frame, context, request, response, controller] {
                SendRpcResponse(conn, frame.request_id, context,
                                request, response, controller);
            }));
        closure.reset(new FunctionClosure(completion));
        completion->Attach(closure);
        const std::weak_ptr<MprpcController> weak_controller(controller);
        const std::weak_ptr<CompletionState> weak_completion(completion);
        deadline_timer = conn->getLoop()->runAfter(
            std::chrono::milliseconds(timeout_ms),
            [weak_controller, weak_completion] {
                const std::shared_ptr<MprpcController> current =
                    weak_controller.lock();
                if (current) current->MarkDeadlineExceeded();
                const std::shared_ptr<CompletionState> current_completion =
                    weak_completion.lock();
                if (current_completion) current_completion->Complete();
            });

        {
            std::lock_guard<std::mutex> lock(active_mutex_);
            const std::string key = ActiveCallKey(conn, frame.request_id);
            ActiveCall active;
            active.controller = controller;
            active.finish = [completion] { completion->Complete(); };
            active.deadline_timer = deadline_timer;
            active.timer_loop = conn->getLoop();
            duplicate_request_id =
                !active_calls_.insert(std::make_pair(key, active)).second;
        }
    }
    catch (const std::exception &exception)
    {
        admission_->Release();
        if (deadline_timer.valid())
        {
            try { conn->getLoop()->cancel(deadline_timer); }
            catch (...) { LOG_ERROR << "deadline timer cleanup failed"; }
        }
        if (completion) completion->Detach();
        SendStatus(conn, frame.request_id,
                   mprpc::RPC_STATUS_INTERNAL,
                   std::string("failed to initialize server call: ") +
                       exception.what());
        return;
    }
    catch (...)
    {
        admission_->Release();
        if (deadline_timer.valid())
        {
            try { conn->getLoop()->cancel(deadline_timer); }
            catch (...) { LOG_ERROR << "deadline timer cleanup failed"; }
        }
        if (completion) completion->Detach();
        SendStatus(conn, frame.request_id,
                   mprpc::RPC_STATUS_INTERNAL,
                   "failed to initialize server call");
        return;
    }
    if (duplicate_request_id)
    {
        admission_->Release();
        try { conn->getLoop()->cancel(deadline_timer); }
        catch (...) { LOG_ERROR << "deadline timer cleanup failed"; }
        completion->Detach();
        SendStatus(conn, frame.request_id,
                   mprpc::RPC_STATUS_ALREADY_EXISTS,
                   "duplicate in-flight request id");
        return;
    }
    ++in_flight_;
    mprpc::SafeMetricIncrement(metrics_.get(), "rpc.server.started");

    google::protobuf::Service *service_instance = service->second.service;
    const google::protobuf::MethodDescriptor *method_descriptor =
        method->second;
    bool submitted = false;
    std::string submission_error;
    try
    {
        submitted = executor_ && executor_->Submit(
            [service_instance,
             method_descriptor,
             controller,
             request,
             response,
             completion,
             closure] {
            if (controller->IsCanceled() ||
                controller->DeadlineExceeded())
            {
                if (controller->DeadlineExceeded())
                    controller->MarkDeadlineExceeded();
                completion->Complete();
                completion->Detach();
                return;
            }
            try
            {
                service_instance->CallMethod(
                    method_descriptor,
                    controller.get(),
                    request.get(),
                    response.get(),
                    closure.get());
            }
            catch (const std::exception &exception)
            {
                controller->SetStatus(
                    mprpc::RPC_STATUS_INTERNAL, exception.what());
                completion->Complete();
                completion->Detach();
            }
            catch (...)
            {
                controller->SetStatus(
                    mprpc::RPC_STATUS_INTERNAL,
                    "unknown service exception");
                completion->Complete();
                completion->Detach();
            }
            });
    }
    catch (const std::exception &exception)
    {
        submission_error = exception.what();
    }
    catch (...)
    {
        submission_error = "unknown executor submission exception";
    }
    if (!submitted)
    {
        controller->SetStatus(
            mprpc::RPC_STATUS_RESOURCE_EXHAUSTED,
            submission_error.empty()
                ? "server worker queue is full"
                : "server worker submission failed: " + submission_error);
        mprpc::SafeMetricIncrement(
            metrics_.get(), "rpc.server.worker_queue_rejected");
        completion->Complete();
        completion->Detach();
    }
}

void RpcProvider::SendRpcResponse(
    const TcpConnectionPtr &conn,
    std::uint64_t request_id,
    const mprpc::RpcCallContext &context,
    const std::shared_ptr<google::protobuf::Message> &,
    const std::shared_ptr<google::protobuf::Message> &response,
    const std::shared_ptr<MprpcController> &controller)
{
    ScopeExit finish_active([this, conn, request_id] {
        FinishActiveCall(conn, request_id);
    });
    mprpc::RpcStatusCode status = controller->StatusCode();
    std::string message = controller->ErrorText();
    if (controller->DeadlineExceeded())
    {
        status = mprpc::RPC_STATUS_DEADLINE_EXCEEDED;
        message = "RPC deadline exceeded on server";
    }

    std::string body;
    if (status == mprpc::RPC_STATUS_OK && !response->SerializeToString(&body))
    {
        status = mprpc::RPC_STATUS_INTERNAL;
        message = "failed to serialize response body";
    }
    SendStatus(conn, request_id, status, message, body,
               controller->ResponseMetadata());

    std::vector<std::shared_ptr<mprpc::ServerInterceptor>> interceptors;
    {
        std::lock_guard<std::mutex> lock(interceptor_mutex_);
        interceptors = interceptors_;
    }
    for (auto it = interceptors.rbegin(); it != interceptors.rend(); ++it)
    {
        if (!*it) continue;
        try
        {
            (*it)->AfterCall(context, status, message);
        }
        catch (const std::exception &exception)
        {
            LOG_ERROR << "server interceptor AfterCall failed: " << exception.what();
        }
        catch (...)
        {
            LOG_ERROR << "server interceptor AfterCall failed with unknown exception";
        }
    }

    const double latency_ms = static_cast<double>(
        std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - context.started_at).count()) /
        1000.0;
    mprpc::SafeMetricIncrement(
        metrics_.get(),
        status == mprpc::RPC_STATUS_OK
            ? "rpc.server.succeeded"
            : "rpc.server.failed");
    mprpc::SafeMetricObserve(
        metrics_.get(), "rpc.server.latency_ms", latency_ms);
    LOG_INFO << "rpc server completed request_id=" << request_id
             << " service=" << context.service << " method=" << context.method
             << " status=" << mprpc::StatusCodeName(status)
             << " latency_ms=" << latency_ms;
}

void RpcProvider::SendStatus(const TcpConnectionPtr &conn,
                             std::uint64_t request_id,
                             mprpc::RpcStatusCode status,
                             const std::string &message,
                             const std::string &body,
                             const mprpc::Metadata &metadata)
{
    mprpc::Metadata safe_metadata = metadata;
    std::string safe_message = message;
    std::string metadata_error;
    if (!mprpc::ValidateMetadata(safe_metadata, &metadata_error))
    {
        status = mprpc::RPC_STATUS_INTERNAL;
        safe_message = "invalid response metadata: " + metadata_error;
        safe_metadata.clear();
    }
    mprpc::ResponseHeader header;
    header.set_status_code(status);
    header.set_status_message(safe_message);
    for (const auto &entry : safe_metadata)
    {
        mprpc::MetadataEntry *metadata_entry = header.add_metadata();
        metadata_entry->set_key(entry.first);
        metadata_entry->set_value(entry.second);
    }
    mprpc::RpcFrame frame;
    frame.type = mprpc::RpcFrameType::kResponse;
    frame.request_id = request_id;
    frame.body = body;
    std::string error;
    if (!header.SerializeToString(&frame.header))
    {
        LOG_ERROR << "failed to serialize response header request_id=" << request_id;
        return;
    }
    const std::string encoded = codec_.Encode(frame, &error);
    if (encoded.empty())
    {
        LOG_ERROR << "failed to encode response request_id=" << request_id
                  << " error=" << error;
        return;
    }
    conn->send(encoded);
}

void RpcProvider::FinishActiveCall(const TcpConnectionPtr &conn,
                                   std::uint64_t request_id)
{
    ActiveCall active;
    bool removed = false;
    {
        std::lock_guard<std::mutex> lock(active_mutex_);
        const auto found =
            active_calls_.find(ActiveCallKey(conn, request_id));
        if (found != active_calls_.end())
        {
            active = found->second;
            active_calls_.erase(found);
            removed = true;
        }
    }
    if (!removed) return;
    if (active.timer_loop && active.deadline_timer.valid())
    {
        try
        {
            active.timer_loop->cancel(active.deadline_timer);
        }
        catch (const std::exception &exception)
        {
            LOG_ERROR << "deadline timer cancellation failed: "
                      << exception.what();
        }
        catch (...)
        {
            LOG_ERROR << "deadline timer cancellation failed: unknown";
        }
    }
    if (admission_) admission_->Release();
    if (in_flight_.fetch_sub(1) == 1) drained_condition_.notify_all();
}
