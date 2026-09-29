#include "clienttransport.h"
#include "mprpcapplication.h"
#include "mprpcprovider.h"
#include "rpcheader.pb.h"
#include "rpcprotocol.h"
#include "user.pb.h"

#include <arpa/inet.h>
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <future>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>

namespace {

struct ServiceState
{
    std::mutex mutex;
    std::condition_variable condition;
    bool hold_started = false;
    bool release_hold = false;
    bool deadline_started = false;
    bool late_done = false;
    bool observed_cancellation = false;
};

class TestUserService : public fixbug::UserServiceRpc
{
public:
    explicit TestUserService(const std::shared_ptr<ServiceState> &state)
        : state_(state)
    {
    }

    void Login(google::protobuf::RpcController *controller,
               const fixbug::LoginRequest *request,
               fixbug::LoginResponse *response,
               google::protobuf::Closure *done) override
    {
        if (request->name() == "hold")
        {
            std::unique_lock<std::mutex> lock(state_->mutex);
            state_->hold_started = true;
            state_->condition.notify_all();
            state_->condition.wait(lock, [this] {
                return state_->release_hold;
            });
        }
        else if (request->name() == "deadline")
        {
            {
                std::lock_guard<std::mutex> lock(state_->mutex);
                state_->deadline_started = true;
            }
            state_->condition.notify_all();
            std::this_thread::sleep_for(std::chrono::milliseconds(150));
            {
                std::lock_guard<std::mutex> lock(state_->mutex);
                state_->observed_cancellation = controller->IsCanceled();
            }
        }

        response->mutable_result()->set_errcode(0);
        response->set_sucess(true);
        done->Run();
        if (request->name() == "deadline")
        {
            {
                std::lock_guard<std::mutex> lock(state_->mutex);
                state_->late_done = true;
            }
            state_->condition.notify_all();
        }
    }

private:
    std::shared_ptr<ServiceState> state_;
};

class FakeRegistry : public mprpc::Registry
{
public:
    FakeRegistry() : registered_(false), unregistered_(false) {}

    bool Register(const mprpc::ServiceInstance &instance,
                  std::string *) override
    {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            instance_ = instance;
            registered_ = true;
        }
        condition_.notify_all();
        return true;
    }

    void Unregister(const mprpc::ServiceInstance &) override
    {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            unregistered_ = true;
        }
        condition_.notify_all();
    }

    mprpc::ServiceInstance WaitForRegistration()
    {
        std::unique_lock<std::mutex> lock(mutex_);
        assert(condition_.wait_for(lock, std::chrono::seconds(3), [this] {
            return registered_;
        }));
        return instance_;
    }

    void WaitForUnregistration()
    {
        std::unique_lock<std::mutex> lock(mutex_);
        assert(condition_.wait_for(lock, std::chrono::seconds(3), [this] {
            return unregistered_;
        }));
    }

private:
    std::mutex mutex_;
    std::condition_variable condition_;
    bool registered_;
    bool unregistered_;
    mprpc::ServiceInstance instance_;
};

std::uint16_t ReservePort()
{
    const int socket_fd = ::socket(AF_INET, SOCK_STREAM, 0);
    assert(socket_fd >= 0);
    sockaddr_in address;
    std::memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = 0;
    assert(::bind(socket_fd,
                  reinterpret_cast<sockaddr *>(&address),
                  sizeof(address)) == 0);
    socklen_t length = sizeof(address);
    assert(::getsockname(socket_fd,
                         reinterpret_cast<sockaddr *>(&address),
                         &length) == 0);
    const std::uint16_t port = ntohs(address.sin_port);
    ::close(socket_fd);
    return port;
}

std::string MakeRequest(std::uint64_t request_id,
                        const std::string &name,
                        std::uint32_t timeout_ms)
{
    fixbug::LoginRequest request;
    request.set_name(name);
    request.set_pwd("secret");
    mprpc::RequestHeader header;
    header.set_service_name("UserServiceRpc");
    header.set_method_name("Login");
    header.set_timeout_ms(timeout_ms);

    mprpc::RpcFrame frame;
    frame.type = mprpc::RpcFrameType::kRequest;
    frame.request_id = request_id;
    assert(header.SerializeToString(&frame.header));
    assert(request.SerializeToString(&frame.body));
    std::string error;
    const std::string encoded = mprpc::RpcFrameCodec().Encode(frame, &error);
    assert(!encoded.empty());
    return encoded;
}

struct ResultWaiter
{
    std::mutex mutex;
    std::condition_variable condition;
    bool completed = false;
    mprpc::RpcStatusCode status = mprpc::RPC_STATUS_UNKNOWN;

    void Complete(const mprpc::TransportResult &result)
    {
        assert(result.status == mprpc::RPC_STATUS_OK);
        mprpc::ResponseHeader header;
        assert(header.ParseFromString(result.frame.header));
        {
            std::lock_guard<std::mutex> lock(mutex);
            status = header.status_code();
            completed = true;
        }
        condition.notify_one();
    }

    mprpc::RpcStatusCode Wait()
    {
        std::unique_lock<std::mutex> lock(mutex);
        assert(condition.wait_for(lock, std::chrono::seconds(3), [this] {
            return completed;
        }));
        return status;
    }
};

} // namespace

int main()
{
    const std::uint16_t port = ReservePort();
    const std::string config_path =
        "/tmp/mprpc-provider-resilience-" +
        std::to_string(static_cast<long long>(::getpid())) + ".config";
    {
        std::ofstream config(config_path.c_str());
        assert(config.good());
        config << "rpcserverip=127.0.0.1\n"
               << "rpcserverport=" << port << "\n"
               << "rpciothreads=1\n";
    }
    char program[] = "rpc_provider_resilience_test";
    char option[] = "-i";
    char *path = const_cast<char *>(config_path.c_str());
    char *arguments[] = {program, option, path, nullptr};
    MprpcApplication::Init(3, arguments);

    const std::shared_ptr<ServiceState> service_state(new ServiceState());
    const std::shared_ptr<FakeRegistry> registry(new FakeRegistry());
    std::promise<std::shared_ptr<RpcProvider>> provider_created;
    std::thread provider_thread([&] {
        TestUserService service(service_state);
        const std::shared_ptr<RpcProvider> provider(new RpcProvider());
        provider->SetRegistry(registry);
        provider->SetRuntimeLimits(1, 1, 1);
        provider->NotifyService(&service);
        provider_created.set_value(provider);
        provider->Run();
    });
    std::shared_ptr<RpcProvider> provider =
        provider_created.get_future().get();

    const mprpc::ServiceInstance instance = registry->WaitForRegistration();
    assert(instance.endpoint ==
           "127.0.0.1:" + std::to_string(port));

    const std::shared_ptr<mprpc::MetricsSink> metrics(
        new mprpc::InMemoryMetricsSink());
    const std::shared_ptr<mprpc::TransportCredentials> credentials(
        new mprpc::InsecureTransportCredentials());
    mprpc::ClientTransportManager manager(
        16,
        1024U * 1024U,
        std::chrono::milliseconds(500),
        credentials,
        metrics);
    const std::shared_ptr<mprpc::ClientTransport> transport =
        manager.Get(instance.endpoint);

    ResultWaiter held;
    std::string error;
    assert(transport->StartCall(
        1,
        MakeRequest(1, "hold", 2000),
        std::chrono::steady_clock::now() + std::chrono::seconds(2),
        [] { return false; },
        [&](const mprpc::TransportResult &result) { held.Complete(result); },
        &error));
    {
        std::unique_lock<std::mutex> lock(service_state->mutex);
        assert(service_state->condition.wait_for(
            lock, std::chrono::seconds(3), [&] {
                return service_state->hold_started;
            }));
    }

    ResultWaiter overloaded;
    assert(transport->StartCall(
        2,
        MakeRequest(2, "normal", 1000),
        std::chrono::steady_clock::now() + std::chrono::seconds(1),
        [] { return false; },
        [&](const mprpc::TransportResult &result) {
            overloaded.Complete(result);
        },
        &error));
    assert(overloaded.Wait() == mprpc::RPC_STATUS_RESOURCE_EXHAUSTED);

    {
        std::lock_guard<std::mutex> lock(service_state->mutex);
        service_state->release_hold = true;
    }
    service_state->condition.notify_all();
    assert(held.Wait() == mprpc::RPC_STATUS_OK);

    ResultWaiter deadline;
    assert(transport->StartCall(
        3,
        MakeRequest(3, "deadline", 50),
        std::chrono::steady_clock::now() + std::chrono::seconds(1),
        [] { return false; },
        [&](const mprpc::TransportResult &result) {
            deadline.Complete(result);
        },
        &error));
    assert(deadline.Wait() == mprpc::RPC_STATUS_DEADLINE_EXCEEDED);
    {
        std::unique_lock<std::mutex> lock(service_state->mutex);
        assert(service_state->condition.wait_for(
            lock, std::chrono::seconds(3), [&] {
                return service_state->late_done;
            }));
        assert(service_state->observed_cancellation);
    }

    manager.Shutdown();
    provider->Stop(std::chrono::seconds(2));
    registry->WaitForUnregistration();
    // Let the provider thread release the final reference so EventLoop and
    // TcpServer are destroyed on the same thread that created them.
    provider.reset();
    provider_thread.join();
    ::unlink(config_path.c_str());

    std::cout << "rpc_provider_resilience_test passed" << std::endl;
    return 0;
}
