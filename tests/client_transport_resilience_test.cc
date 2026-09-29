#include "clienttransport.h"

#include <arpa/inet.h>
#include <atomic>
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <future>
#include <iostream>
#include <map>
#include <mutex>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>

namespace {

int CreateListener(std::uint16_t *port)
{
    const int listen_fd = ::socket(AF_INET, SOCK_STREAM, 0);
    assert(listen_fd >= 0);
    int reuse = 1;
    ::setsockopt(listen_fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
    sockaddr_in address;
    std::memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = 0;
    assert(::bind(listen_fd,
                  reinterpret_cast<sockaddr *>(&address),
                  sizeof(address)) == 0);
    assert(::listen(listen_fd, 4) == 0);
    socklen_t length = sizeof(address);
    assert(::getsockname(listen_fd,
                         reinterpret_cast<sockaddr *>(&address),
                         &length) == 0);
    *port = ntohs(address.sin_port);
    return listen_fd;
}

std::string EncodedRequest(std::uint64_t request_id)
{
    mprpc::RpcFrame request;
    request.type = mprpc::RpcFrameType::kRequest;
    request.request_id = request_id;
    request.body = "payload";
    std::string error;
    const std::string encoded = mprpc::RpcFrameCodec().Encode(request, &error);
    assert(!encoded.empty());
    return encoded;
}

void RunLifecycleTest(bool cancel_call)
{
    std::uint16_t port = 0;
    const int listen_fd = CreateListener(&port);
    std::promise<void> accepted;
    std::thread server([listen_fd, &accepted] {
        const int connection = ::accept(listen_fd, nullptr, nullptr);
        assert(connection >= 0);
        accepted.set_value();
        char buffer[4096];
        while (::recv(connection, buffer, sizeof(buffer), 0) > 0)
        {
        }
        ::close(connection);
        ::close(listen_fd);
    });

    const std::shared_ptr<mprpc::InMemoryMetricsSink> metrics(
        new mprpc::InMemoryMetricsSink());
    const std::shared_ptr<mprpc::TransportCredentials> credentials(
        new mprpc::InsecureTransportCredentials());
    mprpc::ClientTransportManager manager(
        1,
        1024U * 1024U,
        std::chrono::milliseconds(500),
        credentials,
        metrics);
    const std::string endpoint =
        "127.0.0.1:" + std::to_string(port);
    mprpc::ServiceInstance instance;
    instance.id = "lifecycle";
    instance.service = "svc";
    instance.endpoint = endpoint;
    manager.UpdateServiceInstances(
        "svc", std::vector<mprpc::ServiceInstance>{instance});
    const std::shared_ptr<mprpc::ClientTransport> transport =
        manager.Get(endpoint);

    std::atomic_bool cancelled(false);
    std::mutex mutex;
    std::condition_variable condition;
    bool completed = false;
    mprpc::TransportResult final_result;
    std::string error;
    const std::chrono::steady_clock::time_point started =
        std::chrono::steady_clock::now();
    assert(transport->StartCall(
        1,
        EncodedRequest(1),
        // Leave enough budget for a heavily scheduled CI worker to establish
        // the connection. The assertion below still verifies that the call is
        // completed by its RPC deadline rather than by peer EOF.
        started + (cancel_call ? std::chrono::seconds(2)
                               : std::chrono::milliseconds(500)),
        [&] { return cancelled.load(); },
        [&](const mprpc::TransportResult &result) {
            {
                std::lock_guard<std::mutex> lock(mutex);
                final_result = result;
                completed = true;
            }
            condition.notify_one();
        },
        &error));

    // A brief resolver removal must not strand an endpoint in the retired
    // state when it reappears while an existing call is still draining.
    manager.UpdateServiceInstances(
        "svc", std::vector<mprpc::ServiceInstance>());
    manager.UpdateServiceInstances(
        "svc", std::vector<mprpc::ServiceInstance>{instance});

    // The in-flight cap is enforced before any additional memory is queued.
    assert(!transport->StartCall(
        2,
        EncodedRequest(2),
        started + std::chrono::seconds(2),
        [] { return false; },
        [](const mprpc::TransportResult &) {},
        &error));
    assert(error == "maximum in-flight requests reached");

    std::future<void> accepted_future = accepted.get_future();
    const std::future_status accept_status = accepted_future.wait_for(
        std::chrono::seconds(2));
    if (accept_status != std::future_status::ready)
    {
        std::cerr << "listener did not accept: state="
                  << static_cast<int>(transport->State())
                  << " in_flight=" << transport->InFlight()
                  << " pending_bytes=" << transport->PendingBytes();
        const std::map<std::string, std::uint64_t> counters =
            metrics->Counters();
        for (const auto &entry : counters)
            std::cerr << " " << entry.first << "=" << entry.second;
        std::cerr << std::endl;
    }
    assert(accept_status == std::future_status::ready);
    if (cancel_call) cancelled = true;

    {
        std::unique_lock<std::mutex> lock(mutex);
        assert(condition.wait_for(
            lock, std::chrono::seconds(2), [&] { return completed; }));
    }
    assert(final_result.status ==
           (cancel_call ? mprpc::RPC_STATUS_CANCELLED
                        : mprpc::RPC_STATUS_DEADLINE_EXCEEDED));
    assert(std::chrono::steady_clock::now() - started <
           std::chrono::seconds(1));
    assert(transport->InFlight() == 0);
    assert(transport->PendingBytes() == 0);

    manager.Shutdown();
    server.join();
}

} // namespace

int main()
{
    // Preserve diagnostic logs if an assertion aborts a repeated CI run.
    ::setvbuf(stdout, nullptr, _IONBF, 0);
    const std::shared_ptr<mprpc::MetricsSink> metrics(
        new mprpc::InMemoryMetricsSink());
    const std::shared_ptr<mprpc::TransportCredentials> credentials(
        new mprpc::InsecureTransportCredentials());

    {
        mprpc::ClientTransportManager manager(
            4, 32, std::chrono::milliseconds(50), credentials, metrics);
        const std::shared_ptr<mprpc::ClientTransport> transport =
            manager.Get("127.0.0.1:1");
        std::string error;
        assert(!transport->StartCall(
            1,
            std::string(64, 'x'),
            std::chrono::steady_clock::now() + std::chrono::seconds(1),
            [] { return false; },
            [](const mprpc::TransportResult &) {},
            &error));
        assert(error == "maximum pending send bytes reached");
        assert(transport->InFlight() == 0);
        assert(transport->PendingBytes() == 0);
    }

    {
        mprpc::ClientTransportManager manager(
            4, 1024, std::chrono::milliseconds(50), credentials, metrics);
        mprpc::ServiceInstance instance;
        instance.id = "retired";
        instance.service = "svc";
        instance.endpoint = "127.0.0.1:2";
        manager.UpdateServiceInstances(
            "svc", std::vector<mprpc::ServiceInstance>{instance});
        const std::shared_ptr<mprpc::ClientTransport> transport =
            manager.Get(instance.endpoint);
        manager.UpdateServiceInstances(
            "svc", std::vector<mprpc::ServiceInstance>());
        std::string error;
        assert(!transport->StartCall(
            1,
            EncodedRequest(1),
            std::chrono::steady_clock::now() + std::chrono::seconds(1),
            [] { return false; },
            [](const mprpc::TransportResult &) {},
            &error));
        assert(error == "endpoint transport is retired" ||
               error == "transport is shutting down");
    }

    RunLifecycleTest(false);
    RunLifecycleTest(true);

    std::cout << "client_transport_resilience_test passed" << std::endl;
    return 0;
}
