#ifndef MPRPC_CLIENTTRANSPORT_H
#define MPRPC_CLIENTTRANSPORT_H

#include "TimerId.h"
#include "rpcgovernance.h"
#include "rpcprotocol.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

class Buffer;
class EventLoop;
class EventLoopThread;
class TcpClient;
class TcpConnection;
class Timestamp;
using TcpConnectionPtr = std::shared_ptr<TcpConnection>;

namespace mprpc {

enum class ConnectivityState {
    kIdle,
    kConnecting,
    kReady,
    kTransientFailure,
    kShutdown
};

struct TransportResult {
    RpcStatusCode status;
    FailureOrigin origin;
    std::string message;
    RpcFrame frame;
    bool bytes_sent;
    bool bytes_received;

    TransportResult()
        : status(RPC_STATUS_UNKNOWN),
          origin(FailureOrigin::kNone),
          bytes_sent(false),
          bytes_received(false) {}
};

class ClientTransport {
public:
    using Completion = std::function<void(const TransportResult &)>;
    virtual ~ClientTransport() {}

    virtual bool StartCall(std::uint64_t request_id,
                           const std::string &encoded_frame,
                           std::chrono::steady_clock::time_point deadline,
                           const std::function<bool()> &cancelled,
                           const Completion &completion,
                           std::string *error) = 0;
    virtual void Cancel(std::uint64_t request_id) = 0;
    virtual void Activate() = 0;
    virtual void Retire() = 0;
    virtual ConnectivityState State() const = 0;
    virtual std::size_t InFlight() const = 0;
    virtual std::size_t PendingBytes() const = 0;
    virtual void Shutdown() = 0;
};

class EndpointTransport : public ClientTransport,
                          public std::enable_shared_from_this<EndpointTransport>
{
public:
    static std::shared_ptr<EndpointTransport> Create(
        EventLoop *loop,
        const std::string &endpoint,
        std::size_t max_in_flight,
        std::size_t max_pending_bytes,
        std::chrono::milliseconds connect_timeout,
        const std::shared_ptr<TransportCredentials> &credentials,
        const std::shared_ptr<MetricsSink> &metrics);
    ~EndpointTransport() override;

    bool StartCall(std::uint64_t request_id,
                   const std::string &encoded_frame,
                   std::chrono::steady_clock::time_point deadline,
                   const std::function<bool()> &cancelled,
                   const Completion &completion,
                   std::string *error) override;
    void Cancel(std::uint64_t request_id) override;
    void Activate() override;
    void Retire() override;
    ConnectivityState State() const override;
    std::size_t InFlight() const override;
    std::size_t PendingBytes() const override;
    void Shutdown() override;

private:
    EndpointTransport(EventLoop *loop,
                      const std::string &endpoint,
                      std::size_t max_in_flight,
                      std::size_t max_pending_bytes,
                      std::chrono::milliseconds connect_timeout,
                      const std::shared_ptr<TransportCredentials> &credentials,
                      const std::shared_ptr<MetricsSink> &metrics);
    void Initialize();

    struct PendingCall {
        std::chrono::steady_clock::time_point deadline;
        std::function<bool()> cancelled;
        Completion completion;
        std::string encoded_frame;
        std::size_t request_bytes;
        bool bytes_sent;
    };

    void StartCallInLoop(std::uint64_t request_id);
    void ConnectIfNeeded();
    void StartConnect();
    void HandleConnectTimeout(std::uint64_t generation);
    void HandleConnectFailure(const std::string &message);
    void OnConnection(const TcpConnectionPtr &connection);
    void OnMessage(const TcpConnectionPtr &connection,
                   Buffer *buffer,
                   Timestamp receive_time);
    void OnHighWater(const TcpConnectionPtr &connection, std::size_t bytes);
    void SendPending();
    void SendOne(std::uint64_t request_id);
    void SendControl(RpcFrameType type, std::uint64_t request_id);
    void HandleFrame(const RpcFrame &frame);
    void Maintenance();
    void CancelInLoop(std::uint64_t request_id,
                      RpcStatusCode status,
                      FailureOrigin origin,
                      const std::string &message);
    void FailAll(RpcStatusCode status,
                 FailureOrigin origin,
                 const std::string &message);
    void Complete(std::uint64_t request_id, const TransportResult &result);
    void ShutdownInLoop();

    EventLoop *loop_;
    std::string endpoint_;
    std::size_t max_in_flight_;
    std::size_t max_pending_bytes_;
    std::chrono::milliseconds connect_timeout_;
    std::shared_ptr<TransportCredentials> credentials_;
    std::shared_ptr<MetricsSink> metrics_;
    RpcFrameCodec codec_;
    bool valid_endpoint_;
    std::unique_ptr<TcpClient> client_;

    mutable std::mutex state_mutex_;
    ConnectivityState state_;
    std::chrono::steady_clock::time_point last_activity_;
    std::chrono::steady_clock::time_point ping_sent_at_;
    bool awaiting_pong_;
    unsigned int connection_failures_;
    std::chrono::steady_clock::time_point next_connect_at_;
    std::uint64_t connect_generation_;
    TimerId connect_timeout_timer_;
    TimerId reconnect_timer_;
    TimerId maintenance_timer_;

    mutable std::mutex pending_mutex_;
    std::map<std::uint64_t, PendingCall> pending_;
    std::size_t pending_bytes_;

    std::atomic_bool stopping_;
    std::atomic_bool retired_;
};

class ClientTransportManager
{
public:
    // Source-compatible constructor kept for code written against the first
    // long-connection transport API.
    ClientTransportManager(
        std::size_t max_in_flight,
        const std::shared_ptr<TransportCredentials> &credentials,
        const std::shared_ptr<MetricsSink> &metrics);

    ClientTransportManager(
        std::size_t max_in_flight = 1024,
        std::size_t max_pending_bytes = 64U * 1024U * 1024U,
        std::chrono::milliseconds connect_timeout = std::chrono::milliseconds(2000),
        const std::shared_ptr<TransportCredentials> &credentials =
            std::shared_ptr<TransportCredentials>(new InsecureTransportCredentials()),
        const std::shared_ptr<MetricsSink> &metrics =
            std::shared_ptr<MetricsSink>(new NullMetricsSink()));
    ~ClientTransportManager();

    std::shared_ptr<ClientTransport> Get(const std::string &endpoint);
    void UpdateServiceInstances(
        const std::string &service,
        const std::vector<ServiceInstance> &instances);
    TimerId RunAfter(std::chrono::milliseconds delay,
                     const std::function<void()> &callback);
    void Shutdown();

private:
    void PruneShutdownTransports();

    std::size_t max_in_flight_;
    std::size_t max_pending_bytes_;
    std::chrono::milliseconds connect_timeout_;
    std::shared_ptr<TransportCredentials> credentials_;
    std::shared_ptr<MetricsSink> metrics_;
    std::unique_ptr<EventLoopThread> io_thread_;
    EventLoop *io_loop_;
    std::atomic_bool stopping_;
    std::mutex mutex_;
    std::map<std::string, std::shared_ptr<ClientTransport>> transports_;
    std::map<std::string, std::set<std::string>> service_endpoints_;
};

} // namespace mprpc

#endif // MPRPC_CLIENTTRANSPORT_H
