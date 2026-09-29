#include "clienttransport.h"

#include "Buffer.h"
#include "EventLoop.h"
#include "EventLoopThread.h"
#include "InetAddress.h"
#include "Log/Logging.h"
#include "TcpClient.h"
#include "TcpConnection.h"

#include <algorithm>
#include <cstdlib>
#include <exception>
#include <limits>
#include <vector>

namespace mprpc {
namespace {

bool SplitEndpoint(const std::string &endpoint,
                   std::string *host,
                   std::uint16_t *port)
{
    const std::size_t separator = endpoint.rfind(':');
    if (separator == std::string::npos ||
        separator == 0 ||
        separator + 1 >= endpoint.size())
        return false;
    const std::string port_text = endpoint.substr(separator + 1);
    char *end = nullptr;
    const long parsed_port =
        std::strtol(port_text.c_str(), &end, 10);
    if (end == nullptr || *end != '\0' ||
        parsed_port <= 0 || parsed_port > 65535)
        return false;
    *host = endpoint.substr(0, separator);
    *port = static_cast<std::uint16_t>(parsed_port);
    return true;
}

std::chrono::milliseconds Backoff(unsigned int failures)
{
    const unsigned int exponent = std::min(failures, 6U);
    return std::chrono::milliseconds(50U * (1U << exponent));
}

bool IsCancelledSafely(const std::function<bool()> &cancelled)
{
    if (!cancelled) return false;
    try
    {
        return cancelled();
    }
    catch (const std::exception &exception)
    {
        LOG_ERROR << "transport cancellation predicate failed: "
                  << exception.what();
    }
    catch (...)
    {
        LOG_ERROR << "transport cancellation predicate failed: unknown";
    }
    // A broken cancellation predicate must not escape into the I/O loop or
    // leave an unbounded pending call behind.
    return true;
}

void CompleteSafely(const ClientTransport::Completion &completion,
                    const TransportResult &result)
{
    if (!completion) return;
    try
    {
        completion(result);
    }
    catch (const std::exception &exception)
    {
        LOG_ERROR << "transport completion callback failed: "
                  << exception.what();
    }
    catch (...)
    {
        LOG_ERROR << "transport completion callback failed: unknown";
    }
}

} // namespace

EndpointTransport::EndpointTransport(
    EventLoop *loop,
    const std::string &endpoint,
    std::size_t max_in_flight,
    std::size_t max_pending_bytes,
    std::chrono::milliseconds connect_timeout,
    const std::shared_ptr<TransportCredentials> &credentials,
    const std::shared_ptr<MetricsSink> &metrics)
    : loop_(loop),
      endpoint_(endpoint),
      max_in_flight_(max_in_flight == 0 ? 1 : max_in_flight),
      max_pending_bytes_(max_pending_bytes == 0 ? 1 : max_pending_bytes),
      connect_timeout_(connect_timeout.count() <= 0
                           ? std::chrono::milliseconds(1)
                           : connect_timeout),
      credentials_(credentials),
      metrics_(metrics ? metrics
                       : std::shared_ptr<MetricsSink>(new NullMetricsSink())),
      valid_endpoint_(false),
      state_(ConnectivityState::kIdle),
      last_activity_(std::chrono::steady_clock::now()),
      awaiting_pong_(false),
      connection_failures_(0),
      next_connect_at_(std::chrono::steady_clock::now()),
      connect_generation_(0),
      pending_bytes_(0),
      stopping_(false),
      retired_(false)
{
}

std::shared_ptr<EndpointTransport> EndpointTransport::Create(
    EventLoop *loop,
    const std::string &endpoint,
    std::size_t max_in_flight,
    std::size_t max_pending_bytes,
    std::chrono::milliseconds connect_timeout,
    const std::shared_ptr<TransportCredentials> &credentials,
    const std::shared_ptr<MetricsSink> &metrics)
{
    const std::shared_ptr<EndpointTransport> transport(
        new EndpointTransport(loop,
                              endpoint,
                              max_in_flight,
                              max_pending_bytes,
                              connect_timeout,
                              credentials,
                              metrics));
    transport->Initialize();
    return transport;
}

void EndpointTransport::Initialize()
{
    std::string host;
    std::uint16_t port = 0;
    if (!SplitEndpoint(endpoint_, &host, &port))
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        state_ = ConnectivityState::kTransientFailure;
        return;
    }
    valid_endpoint_ = true;
    client_.reset(new TcpClient(loop_, InetAddress(port, host),
                                "MprpcClient-" + endpoint_));
    const std::weak_ptr<EndpointTransport> weak = shared_from_this();
    client_->setConnectionCallback([weak](const TcpConnectionPtr &connection) {
        const std::shared_ptr<EndpointTransport> self = weak.lock();
        if (self) self->OnConnection(connection);
    });
    client_->setMessageCallback(
        [weak](const TcpConnectionPtr &connection,
               Buffer *buffer,
               Timestamp receive_time) {
            const std::shared_ptr<EndpointTransport> self = weak.lock();
            if (self) self->OnMessage(connection, buffer, receive_time);
        });
    client_->setHighWaterMarkCallback(
        [weak](const TcpConnectionPtr &connection, std::size_t bytes) {
            const std::shared_ptr<EndpointTransport> self = weak.lock();
            if (self) self->OnHighWater(connection, bytes);
        },
        max_pending_bytes_);
    client_->setConnectErrorCallback([weak](const std::string &error) {
        const std::shared_ptr<EndpointTransport> self = weak.lock();
        if (self) self->HandleConnectFailure(error);
    });
    maintenance_timer_ = loop_->runEvery(
        std::chrono::milliseconds(10),
        [weak] {
            const std::shared_ptr<EndpointTransport> self = weak.lock();
            if (self) self->Maintenance();
        });
}

EndpointTransport::~EndpointTransport()
{
    if (!stopping_)
        LOG_ERROR << "EndpointTransport destroyed before Shutdown endpoint="
                  << endpoint_;
}

ConnectivityState EndpointTransport::State() const
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    return state_;
}

std::size_t EndpointTransport::InFlight() const
{
    std::lock_guard<std::mutex> lock(pending_mutex_);
    return pending_.size();
}

std::size_t EndpointTransport::PendingBytes() const
{
    std::lock_guard<std::mutex> lock(pending_mutex_);
    return pending_bytes_;
}

bool EndpointTransport::StartCall(
    std::uint64_t request_id,
    const std::string &encoded_frame,
    std::chrono::steady_clock::time_point deadline,
    const std::function<bool()> &cancelled,
    const Completion &completion,
    std::string *error)
{
    if (stopping_ || retired_)
    {
        if (error) *error = retired_ ? "endpoint transport is retired"
                                     : "transport is shutting down";
        return false;
    }
    if (!valid_endpoint_)
    {
        if (error) *error = "invalid endpoint: " + endpoint_;
        return false;
    }
    if (std::chrono::steady_clock::now() >= deadline)
    {
        if (error) *error = "deadline already exceeded";
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(pending_mutex_);
        if (stopping_ || retired_)
        {
            if (error) *error = retired_ ? "endpoint transport is retired"
                                         : "transport is shutting down";
            return false;
        }
        if (pending_.size() >= max_in_flight_)
        {
            if (error) *error = "maximum in-flight requests reached";
            SafeMetricIncrement(metrics_.get(), "transport.backpressure_rejected");
            return false;
        }
        if (encoded_frame.size() > max_pending_bytes_ ||
            pending_bytes_ > max_pending_bytes_ - encoded_frame.size())
        {
            if (error) *error = "maximum pending send bytes reached";
            SafeMetricIncrement(metrics_.get(), "transport.backpressure_bytes_rejected");
            return false;
        }
        if (pending_.count(request_id) != 0)
        {
            if (error) *error = "duplicate request id";
            return false;
        }
        try
        {
            PendingCall pending;
            pending.deadline = deadline;
            pending.cancelled = cancelled;
            pending.completion = completion;
            pending.encoded_frame = encoded_frame;
            pending.request_bytes = encoded_frame.size();
            pending.bytes_sent = false;
            const auto inserted = pending_.insert(
                std::make_pair(request_id, pending));
            if (!inserted.second)
            {
                if (error) *error = "duplicate request id";
                return false;
            }
            pending_bytes_ += pending.request_bytes;
        }
        catch (const std::exception &exception)
        {
            if (error)
                *error = std::string("failed to queue transport call: ") +
                         exception.what();
            return false;
        }
        catch (...)
        {
            if (error) *error = "failed to queue transport call";
            return false;
        }
    }
    const std::shared_ptr<EndpointTransport> self = shared_from_this();
    try
    {
        loop_->queueInLoop([self, request_id] {
            self->StartCallInLoop(request_id);
        });
    }
    catch (...)
    {
        std::lock_guard<std::mutex> lock(pending_mutex_);
        const auto found = pending_.find(request_id);
        if (found != pending_.end())
        {
            pending_bytes_ -= found->second.request_bytes;
            pending_.erase(found);
        }
        if (error) *error = "failed to schedule transport call";
        return false;
    }
    SafeMetricIncrement(metrics_.get(), "transport.calls_started");
    return true;
}

void EndpointTransport::StartCallInLoop(std::uint64_t request_id)
{
    bool exists = false;
    bool expired = false;
    std::function<bool()> cancellation_predicate;
    {
        std::lock_guard<std::mutex> lock(pending_mutex_);
        const auto found = pending_.find(request_id);
        if (found != pending_.end())
        {
            exists = true;
            cancellation_predicate = found->second.cancelled;
            expired = std::chrono::steady_clock::now() >= found->second.deadline;
        }
    }
    if (!exists) return;
    if (IsCancelledSafely(cancellation_predicate))
    {
        CancelInLoop(request_id,
                     RPC_STATUS_CANCELLED,
                     FailureOrigin::kClient,
                     "RPC cancelled");
        return;
    }
    if (expired)
    {
        CancelInLoop(request_id,
                     RPC_STATUS_DEADLINE_EXCEEDED,
                     FailureOrigin::kLocalTimeout,
                     "RPC deadline exceeded");
        return;
    }
    if (client_ && client_->connected())
        SendOne(request_id);
    else
        ConnectIfNeeded();
}

void EndpointTransport::ConnectIfNeeded()
{
    if (stopping_ || retired_ || !client_) return;
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        if (state_ == ConnectivityState::kReady ||
            state_ == ConnectivityState::kConnecting)
            return;
        const std::chrono::steady_clock::time_point now =
            std::chrono::steady_clock::now();
        if (now < next_connect_at_)
        {
            if (!reconnect_timer_.valid())
            {
                const std::weak_ptr<EndpointTransport> weak = shared_from_this();
                reconnect_timer_ = loop_->runAt(next_connect_at_, [weak] {
                    const std::shared_ptr<EndpointTransport> self = weak.lock();
                    if (!self) return;
                    {
                        std::lock_guard<std::mutex> state_lock(self->state_mutex_);
                        self->reconnect_timer_ = TimerId();
                    }
                    self->ConnectIfNeeded();
                });
            }
            return;
        }
    }
    StartConnect();
}

void EndpointTransport::StartConnect()
{
    std::chrono::steady_clock::time_point earliest_deadline =
        std::chrono::steady_clock::now() + connect_timeout_;
    {
        std::lock_guard<std::mutex> lock(pending_mutex_);
        if (pending_.empty()) return;
        for (const auto &entry : pending_)
            earliest_deadline = std::min(earliest_deadline,
                                         entry.second.deadline);
    }
    std::uint64_t generation = 0;
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        if (state_ == ConnectivityState::kReady ||
            state_ == ConnectivityState::kConnecting)
            return;
        state_ = ConnectivityState::kConnecting;
        generation = ++connect_generation_;
    }
    client_->connect();
    const std::chrono::steady_clock::time_point now =
        std::chrono::steady_clock::now();
    const std::chrono::milliseconds delay =
        std::max(std::chrono::milliseconds(1),
                 std::chrono::duration_cast<std::chrono::milliseconds>(
                     earliest_deadline - now));
    const std::weak_ptr<EndpointTransport> weak = shared_from_this();
    connect_timeout_timer_ = loop_->runAfter(delay, [weak, generation] {
        const std::shared_ptr<EndpointTransport> self = weak.lock();
        if (self) self->HandleConnectTimeout(generation);
    });
}

void EndpointTransport::HandleConnectTimeout(std::uint64_t generation)
{
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        if (state_ != ConnectivityState::kConnecting ||
            generation != connect_generation_)
            return;
    }
    client_->stop();
    HandleConnectFailure("connect timed out");
}

void EndpointTransport::HandleConnectFailure(const std::string &message)
{
    if (stopping_) return;
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        if (state_ != ConnectivityState::kConnecting &&
            state_ != ConnectivityState::kIdle &&
            state_ != ConnectivityState::kTransientFailure)
            return;
        state_ = ConnectivityState::kTransientFailure;
        ++connection_failures_;
        next_connect_at_ = std::chrono::steady_clock::now() +
                           Backoff(connection_failures_);
        connect_timeout_timer_ = TimerId();
    }
    SafeMetricIncrement(metrics_.get(), "transport.connect_failure");
    FailAll(RPC_STATUS_UNAVAILABLE,
            FailureOrigin::kLocalConnect,
            "connect failed: " + message);
}

void EndpointTransport::OnConnection(const TcpConnectionPtr &connection)
{
    if (!connection) return;
    if (connection->connected())
    {
        std::string credential_error;
        if (credentials_ &&
            !credentials_->ConfigureSocket(connection->fd(),
                                           true,
                                           &credential_error))
        {
            HandleConnectFailure(
                credential_error.empty() ? "credential setup failed"
                                         : credential_error);
            connection->forceClose();
            return;
        }
        {
            std::lock_guard<std::mutex> lock(state_mutex_);
            state_ = ConnectivityState::kReady;
            connection_failures_ = 0;
            next_connect_at_ = std::chrono::steady_clock::now();
            last_activity_ = std::chrono::steady_clock::now();
            awaiting_pong_ = false;
            if (connect_timeout_timer_.valid())
                loop_->cancel(connect_timeout_timer_);
            connect_timeout_timer_ = TimerId();
        }
        SafeMetricIncrement(metrics_.get(), "transport.connect_success");
        SendPending();
        return;
    }

    if (stopping_) return;
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        state_ = ConnectivityState::kTransientFailure;
        ++connection_failures_;
        next_connect_at_ = std::chrono::steady_clock::now() +
                           Backoff(connection_failures_);
        awaiting_pong_ = false;
    }
    SafeMetricIncrement(metrics_.get(), "transport.disconnects");
    FailAll(RPC_STATUS_UNAVAILABLE,
            FailureOrigin::kLocalReset,
            "peer closed connection");
}

void EndpointTransport::OnMessage(const TcpConnectionPtr &connection,
                                  Buffer *buffer,
                                  Timestamp)
{
    if (!buffer) return;
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        last_activity_ = std::chrono::steady_clock::now();
        awaiting_pong_ = false;
    }
    SafeMetricIncrement(metrics_.get(),
                        "transport.bytes_received",
                        buffer->readableBytes());
    while (buffer->readableBytes() > 0)
    {
        RpcFrame frame;
        std::size_t consumed = 0;
        std::string error;
        const RpcDecodeResult decoded = codec_.DecodeOne(
            buffer->peek(), buffer->readableBytes(),
            &frame, &consumed, &error);
        if (decoded == RpcDecodeResult::kNeedMore) return;
        if (decoded == RpcDecodeResult::kError)
        {
            FailAll(RPC_STATUS_INTERNAL,
                    FailureOrigin::kProtocol,
                    "protocol error: " + error);
            if (connection) connection->forceClose();
            return;
        }
        buffer->retrieve(consumed);
        HandleFrame(frame);
    }
}

void EndpointTransport::OnHighWater(const TcpConnectionPtr &connection,
                                    std::size_t bytes)
{
    SafeMetricIncrement(metrics_.get(), "transport.high_water_events");
    SafeMetricObserve(metrics_.get(),
                      "transport.high_water_bytes",
                      static_cast<double>(bytes));
    FailAll(RPC_STATUS_RESOURCE_EXHAUSTED,
            FailureOrigin::kLocalReset,
            "transport send buffer exceeded high-water mark");
    if (connection) connection->forceClose();
}

void EndpointTransport::SendPending()
{
    std::vector<std::uint64_t> request_ids;
    {
        std::lock_guard<std::mutex> lock(pending_mutex_);
        request_ids.reserve(pending_.size());
        for (const auto &entry : pending_)
            if (!entry.second.bytes_sent) request_ids.push_back(entry.first);
    }
    for (std::uint64_t request_id : request_ids) SendOne(request_id);
}

void EndpointTransport::SendOne(std::uint64_t request_id)
{
    const TcpConnectionPtr connection = client_ ? client_->connection()
                                                 : TcpConnectionPtr();
    if (!connection || !connection->connected()) return;
    std::string encoded;
    {
        std::lock_guard<std::mutex> lock(pending_mutex_);
        const auto found = pending_.find(request_id);
        if (found == pending_.end() || found->second.bytes_sent) return;
        if (std::chrono::steady_clock::now() >= found->second.deadline) return;
        encoded = found->second.encoded_frame;
        found->second.bytes_sent = true;
        found->second.encoded_frame.clear();
    }
    connection->send(encoded);
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        last_activity_ = std::chrono::steady_clock::now();
    }
    SafeMetricIncrement(metrics_.get(), "transport.bytes_sent", encoded.size());
}

void EndpointTransport::SendControl(RpcFrameType type,
                                    std::uint64_t request_id)
{
    const TcpConnectionPtr connection = client_ ? client_->connection()
                                                 : TcpConnectionPtr();
    if (!connection || !connection->connected()) return;
    RpcFrame frame;
    frame.type = type;
    frame.request_id = request_id;
    std::string error;
    const std::string encoded = codec_.Encode(frame, &error);
    if (!encoded.empty()) connection->send(encoded);
}

void EndpointTransport::HandleFrame(const RpcFrame &frame)
{
    if (frame.type == RpcFrameType::kPing)
    {
        SendControl(RpcFrameType::kPong, frame.request_id);
        return;
    }
    if (frame.type == RpcFrameType::kPong) return;
    if (frame.type != RpcFrameType::kResponse) return;

    TransportResult result;
    result.status = RPC_STATUS_OK;
    result.origin = FailureOrigin::kNone;
    result.frame = frame;
    result.bytes_sent = true;
    result.bytes_received = true;
    Complete(frame.request_id, result);
    SafeMetricIncrement(metrics_.get(), "transport.calls_completed");
}

void EndpointTransport::Maintenance()
{
    if (stopping_) return;
    const std::chrono::steady_clock::time_point now =
        std::chrono::steady_clock::now();
    struct Expired {
        std::uint64_t request_id;
        RpcStatusCode status;
        FailureOrigin origin;
        std::string message;
    };
    struct PendingSnapshot {
        std::uint64_t request_id;
        std::chrono::steady_clock::time_point deadline;
        std::function<bool()> cancelled;
    };
    std::vector<PendingSnapshot> snapshots;
    {
        std::lock_guard<std::mutex> lock(pending_mutex_);
        snapshots.reserve(pending_.size());
        for (const auto &entry : pending_)
            snapshots.push_back(PendingSnapshot{
                entry.first, entry.second.deadline, entry.second.cancelled});
    }
    std::vector<Expired> expired;
    expired.reserve(snapshots.size());
    for (const PendingSnapshot &snapshot : snapshots)
    {
        if (IsCancelledSafely(snapshot.cancelled))
            expired.push_back(Expired{
                snapshot.request_id,
                RPC_STATUS_CANCELLED,
                FailureOrigin::kClient,
                "RPC cancelled"});
        else if (now >= snapshot.deadline)
            expired.push_back(Expired{
                snapshot.request_id,
                RPC_STATUS_DEADLINE_EXCEEDED,
                FailureOrigin::kLocalTimeout,
                "RPC deadline exceeded"});
    }
    for (const Expired &entry : expired)
        CancelInLoop(entry.request_id,
                     entry.status,
                     entry.origin,
                     entry.message);

    int keepalive_action = 0;
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        if (state_ == ConnectivityState::kReady)
        {
            if (awaiting_pong_ &&
                now - ping_sent_at_ > std::chrono::seconds(10))
                keepalive_action = 2;
            else if (!awaiting_pong_ &&
                     now - last_activity_ > std::chrono::seconds(30))
            {
                awaiting_pong_ = true;
                ping_sent_at_ = now;
                keepalive_action = 1;
            }
        }
    }
    if (keepalive_action == 1)
        SendControl(RpcFrameType::kPing, 0);
    else if (keepalive_action == 2)
    {
        const TcpConnectionPtr connection =
            client_ ? client_->connection() : TcpConnectionPtr();
        FailAll(RPC_STATUS_UNAVAILABLE,
                FailureOrigin::kLocalReset,
                "keepalive timeout");
        if (connection) connection->forceClose();
    }

    if (retired_ && InFlight() == 0) ShutdownInLoop();
}

void EndpointTransport::Cancel(std::uint64_t request_id)
{
    if (stopping_) return;
    const std::shared_ptr<EndpointTransport> self = shared_from_this();
    loop_->queueInLoop([self, request_id] {
        self->CancelInLoop(request_id,
                           RPC_STATUS_CANCELLED,
                           FailureOrigin::kClient,
                           "RPC cancelled");
    });
}

void EndpointTransport::CancelInLoop(std::uint64_t request_id,
                                     RpcStatusCode status,
                                     FailureOrigin origin,
                                     const std::string &message)
{
    PendingCall pending;
    bool found = false;
    {
        std::lock_guard<std::mutex> lock(pending_mutex_);
        const auto entry = pending_.find(request_id);
        if (entry != pending_.end())
        {
            pending = entry->second;
            pending_bytes_ -= entry->second.request_bytes;
            pending_.erase(entry);
            found = true;
        }
    }
    if (!found) return;
    if (pending.bytes_sent)
        SendControl(RpcFrameType::kCancel, request_id);
    TransportResult result;
    result.status = status;
    result.origin = origin;
    result.message = message;
    result.bytes_sent = pending.bytes_sent;
    CompleteSafely(pending.completion, result);
    SafeMetricIncrement(metrics_.get(),
                        status == RPC_STATUS_CANCELLED
                            ? "transport.calls_cancelled"
                            : "transport.calls_timed_out");
}

void EndpointTransport::Complete(std::uint64_t request_id,
                                 const TransportResult &result)
{
    Completion completion;
    {
        std::lock_guard<std::mutex> lock(pending_mutex_);
        const auto found = pending_.find(request_id);
        if (found == pending_.end()) return;
        completion = found->second.completion;
        pending_bytes_ -= found->second.request_bytes;
        pending_.erase(found);
    }
    CompleteSafely(completion, result);
}

void EndpointTransport::FailAll(RpcStatusCode status,
                                FailureOrigin origin,
                                const std::string &message)
{
    std::map<std::uint64_t, PendingCall> pending;
    {
        std::lock_guard<std::mutex> lock(pending_mutex_);
        pending.swap(pending_);
        pending_bytes_ = 0;
    }
    for (const auto &entry : pending)
    {
        TransportResult result;
        result.status = status;
        result.origin = origin;
        result.message = message;
        result.bytes_sent = entry.second.bytes_sent;
        CompleteSafely(entry.second.completion, result);
    }
}

void EndpointTransport::Retire()
{
    retired_ = true;
    const std::shared_ptr<EndpointTransport> self = shared_from_this();
    loop_->queueInLoop([self] {
        if (self->retired_ && self->InFlight() == 0)
            self->ShutdownInLoop();
    });
}

void EndpointTransport::Activate()
{
    if (stopping_) return;
    retired_ = false;
    const std::shared_ptr<EndpointTransport> self = shared_from_this();
    loop_->queueInLoop([self] {
        // Retire and Activate are called from Resolver update threads. If the
        // I/O loop observed the retired flag between those two operations it
        // deliberately skipped ConnectIfNeeded(). Re-drive pending work when
        // the endpoint becomes active so a brief snapshot flap cannot strand
        // calls until their deadlines.
        if (!self->stopping_ && !self->retired_ && self->InFlight() != 0)
            self->ConnectIfNeeded();
    });
}

void EndpointTransport::Shutdown()
{
    if (stopping_) return;
    if (loop_->isInLoopThread())
    {
        ShutdownInLoop();
        return;
    }
    std::mutex mutex;
    std::condition_variable condition;
    bool completed = false;
    const std::shared_ptr<EndpointTransport> self = shared_from_this();
    loop_->queueInLoop([self, &mutex, &condition, &completed] {
        self->ShutdownInLoop();
        {
            std::lock_guard<std::mutex> lock(mutex);
            completed = true;
        }
        condition.notify_one();
    });
    std::unique_lock<std::mutex> lock(mutex);
    condition.wait(lock, [&completed] { return completed; });
}

void EndpointTransport::ShutdownInLoop()
{
    bool expected = false;
    if (!stopping_.compare_exchange_strong(expected, true)) return;
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        state_ = ConnectivityState::kShutdown;
    }
    if (maintenance_timer_.valid()) loop_->cancel(maintenance_timer_);
    if (connect_timeout_timer_.valid()) loop_->cancel(connect_timeout_timer_);
    if (reconnect_timer_.valid()) loop_->cancel(reconnect_timer_);
    maintenance_timer_ = TimerId();
    connect_timeout_timer_ = TimerId();
    reconnect_timer_ = TimerId();
    if (client_)
    {
        client_->stop();
        client_.reset();
    }
    FailAll(RPC_STATUS_UNAVAILABLE,
            FailureOrigin::kClient,
            "transport shutdown");
}

ClientTransportManager::ClientTransportManager(
    std::size_t max_in_flight,
    const std::shared_ptr<TransportCredentials> &credentials,
    const std::shared_ptr<MetricsSink> &metrics)
    : ClientTransportManager(max_in_flight,
                             64U * 1024U * 1024U,
                             std::chrono::milliseconds(2000),
                             credentials,
                             metrics)
{
}

ClientTransportManager::ClientTransportManager(
    std::size_t max_in_flight,
    std::size_t max_pending_bytes,
    std::chrono::milliseconds connect_timeout,
    const std::shared_ptr<TransportCredentials> &credentials,
    const std::shared_ptr<MetricsSink> &metrics)
    : max_in_flight_(max_in_flight),
      max_pending_bytes_(max_pending_bytes),
      connect_timeout_(connect_timeout),
      credentials_(credentials),
      metrics_(metrics),
      io_thread_(new EventLoopThread(
          EventLoopThread::ThreadInitCallback(),
          "mprpc-client-io")),
      io_loop_(nullptr),
      stopping_(false)
{
    io_loop_ = io_thread_->startLoop();
}

ClientTransportManager::~ClientTransportManager()
{
    Shutdown();
    io_thread_.reset();
    io_loop_ = nullptr;
}

std::shared_ptr<ClientTransport> ClientTransportManager::Get(
    const std::string &endpoint)
{
    std::lock_guard<std::mutex> lock(mutex_);
    PruneShutdownTransports();
    const auto found = transports_.find(endpoint);
    if (found != transports_.end()) return found->second;
    if (stopping_) return std::shared_ptr<ClientTransport>();
    std::shared_ptr<ClientTransport> transport = EndpointTransport::Create(
        io_loop_,
        endpoint,
        max_in_flight_,
        max_pending_bytes_,
        connect_timeout_,
        credentials_,
        metrics_);
    transports_[endpoint] = transport;
    return transport;
}

void ClientTransportManager::UpdateServiceInstances(
    const std::string &service,
    const std::vector<ServiceInstance> &instances)
{
    std::vector<std::shared_ptr<ClientTransport>> retired;
    std::vector<std::shared_ptr<ClientTransport>> activated;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        std::set<std::string> endpoints;
        for (const ServiceInstance &instance : instances)
            if (!instance.endpoint.empty()) endpoints.insert(instance.endpoint);
        service_endpoints_[service] = endpoints;

        std::set<std::string> active;
        for (const auto &entry : service_endpoints_)
            active.insert(entry.second.begin(), entry.second.end());
        for (const auto &entry : transports_)
        {
            if (active.count(entry.first) == 0)
                retired.push_back(entry.second);
            else
                activated.push_back(entry.second);
        }
        PruneShutdownTransports();
    }
    for (const std::shared_ptr<ClientTransport> &transport : activated)
        transport->Activate();
    for (const std::shared_ptr<ClientTransport> &transport : retired)
        transport->Retire();
}

TimerId ClientTransportManager::RunAfter(
    std::chrono::milliseconds delay,
    const std::function<void()> &callback)
{
    if (stopping_ || !io_loop_) return TimerId();
    return io_loop_->runAfter(delay, callback);
}

void ClientTransportManager::PruneShutdownTransports()
{
    for (auto it = transports_.begin(); it != transports_.end();)
    {
        if (it->second->State() == ConnectivityState::kShutdown)
            it = transports_.erase(it);
        else
            ++it;
    }
}

void ClientTransportManager::Shutdown()
{
    bool expected = false;
    if (!stopping_.compare_exchange_strong(expected, true)) return;
    std::map<std::string, std::shared_ptr<ClientTransport>> transports;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        transports.swap(transports_);
        service_endpoints_.clear();
    }
    for (const auto &entry : transports) entry.second->Shutdown();
}

} // namespace mprpc
