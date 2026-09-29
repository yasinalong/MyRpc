#include "clienttransport.h"

#include <arpa/inet.h>
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <iostream>
#include <mutex>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace {

bool SendAll(int fd, const std::string &data)
{
    std::size_t sent = 0;
    while (sent < data.size())
    {
        const ssize_t count = ::send(fd, data.data() + sent, data.size() - sent, 0);
        if (count <= 0) return false;
        sent += static_cast<std::size_t>(count);
    }
    return true;
}

} // namespace

int main()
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
    assert(::bind(listen_fd, reinterpret_cast<sockaddr *>(&address), sizeof(address)) == 0);
    assert(::listen(listen_fd, 4) == 0);
    socklen_t address_length = sizeof(address);
    assert(::getsockname(listen_fd, reinterpret_cast<sockaddr *>(&address), &address_length) == 0);
    const std::uint16_t port = ntohs(address.sin_port);

    const int call_count = 1000;
    std::thread server([listen_fd, call_count] {
        const int connection = ::accept(listen_fd, nullptr, nullptr);
        assert(connection >= 0);
        mprpc::RpcFrameCodec codec;
        std::string input;
        std::vector<mprpc::RpcFrame> requests;
        char buffer[8192];
        while (static_cast<int>(requests.size()) < call_count)
        {
            const ssize_t count = ::recv(connection, buffer, sizeof(buffer), 0);
            assert(count > 0);
            input.append(buffer, static_cast<std::size_t>(count));
            while (!input.empty())
            {
                mprpc::RpcFrame frame;
                std::size_t consumed = 0;
                std::string error;
                const mprpc::RpcDecodeResult result = codec.DecodeOne(
                    input.data(), input.size(), &frame, &consumed, &error);
                if (result == mprpc::RpcDecodeResult::kNeedMore) break;
                assert(result == mprpc::RpcDecodeResult::kFrame);
                input.erase(0, consumed);
                requests.push_back(frame);
            }
        }
        for (auto it = requests.rbegin(); it != requests.rend(); ++it)
        {
            mprpc::RpcFrame response;
            response.type = mprpc::RpcFrameType::kResponse;
            response.request_id = it->request_id;
            response.body = it->body;
            std::string error;
            assert(SendAll(connection, codec.Encode(response, &error)));
        }
        ::shutdown(connection, SHUT_RDWR);
        ::close(connection);
        ::close(listen_fd);
    });

    const std::string endpoint = "127.0.0.1:" + std::to_string(port);
    const std::shared_ptr<mprpc::MetricsSink> metrics(new mprpc::InMemoryMetricsSink());
    const std::shared_ptr<mprpc::TransportCredentials> credentials(
        new mprpc::InsecureTransportCredentials());
    mprpc::ClientTransportManager transport_manager(1024, credentials, metrics);
    std::shared_ptr<mprpc::ClientTransport> transport = transport_manager.Get(endpoint);
    mprpc::RpcFrameCodec codec;
    std::mutex mutex;
    std::condition_variable condition;
    int completed = 0;
    std::vector<bool> seen(call_count, false);
    for (int i = 0; i < call_count; ++i)
    {
        mprpc::RpcFrame request;
        request.type = mprpc::RpcFrameType::kRequest;
        request.request_id = static_cast<std::uint64_t>(i + 1);
        request.body = std::to_string(i);
        std::string error;
        const std::string encoded = codec.Encode(request, &error);
        assert(transport->StartCall(
            request.request_id,
            encoded,
            std::chrono::steady_clock::now() + std::chrono::seconds(5),
            [] { return false; },
            [&, i](const mprpc::TransportResult &result) {
                assert(result.status == mprpc::RPC_STATUS_OK);
                assert(result.frame.body == std::to_string(i));
                bool last = false;
                {
                    std::lock_guard<std::mutex> lock(mutex);
                    seen[i] = true;
                    ++completed;
                    last = completed == call_count;
                    condition.notify_all();
                }
                // Exercise shutdown from the reader-thread completion path.
                if (last) transport_manager.Shutdown();
            },
            &error));
    }
    {
        std::unique_lock<std::mutex> lock(mutex);
        assert(condition.wait_for(lock, std::chrono::seconds(10), [&] {
            return completed == call_count;
        }));
    }
    for (bool value : seen) assert(value);
    transport->Shutdown();
    server.join();
    std::cout << "client_transport_test passed" << std::endl;
    return 0;
}
