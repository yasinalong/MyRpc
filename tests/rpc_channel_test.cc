#include "mprpcchannel.h"
#include "mprpccontroller.h"
#include "rpcprotocol.h"
#include "rpcheader.pb.h"
#include "user.pb.h"

#include <arpa/inet.h>
#include <atomic>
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

class StaticResolver : public mprpc::Resolver
{
public:
    explicit StaticResolver(const std::string &endpoint)
    {
        instance_.id = "test-instance";
        instance_.service = "UserServiceRpc";
        instance_.endpoint = endpoint;
    }

    std::vector<mprpc::ServiceInstance> Resolve(const std::string &,
                                                std::string *) override
    {
        return std::vector<mprpc::ServiceInstance>(1, instance_);
    }

    void Watch(const std::string &, const UpdateCallback &callback) override
    {
        if (callback) callback(std::vector<mprpc::ServiceInstance>(1, instance_));
    }

private:
    mprpc::ServiceInstance instance_;
};

class NotifyClosure : public google::protobuf::Closure
{
public:
    NotifyClosure(std::mutex *mutex,
                  std::condition_variable *condition,
                  bool *completed)
        : mutex_(mutex), condition_(condition), completed_(completed) {}

    void Run() override
    {
        std::lock_guard<std::mutex> lock(*mutex_);
        *completed_ = true;
        condition_->notify_all();
    }

private:
    std::mutex *mutex_;
    std::condition_variable *condition_;
    bool *completed_;
};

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

std::string SuccessResponse(std::uint64_t request_id)
{
    fixbug::LoginResponse response;
    response.mutable_result()->set_errcode(0);
    response.mutable_result()->set_errmsg("");
    response.set_sucess(true);
    mprpc::ResponseHeader header;
    header.set_status_code(mprpc::RPC_STATUS_OK);
    mprpc::RpcFrame frame;
    frame.type = mprpc::RpcFrameType::kResponse;
    frame.request_id = request_id;
    assert(header.SerializeToString(&frame.header));
    assert(response.SerializeToString(&frame.body));
    std::string error;
    return mprpc::RpcFrameCodec().Encode(frame, &error);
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
    assert(::listen(listen_fd, 1) == 0);
    socklen_t address_length = sizeof(address);
    assert(::getsockname(listen_fd, reinterpret_cast<sockaddr *>(&address), &address_length) == 0);
    const std::string endpoint = "127.0.0.1:" + std::to_string(ntohs(address.sin_port));

    std::atomic_bool saw_cancel(false);
    std::thread server([listen_fd, &saw_cancel] {
        const int fd = ::accept(listen_fd, nullptr, nullptr);
        assert(fd >= 0);
        mprpc::RpcFrameCodec codec;
        std::string input;
        char buffer[8192];
        int requests = 0;
        while (!saw_cancel)
        {
            const ssize_t count = ::recv(fd, buffer, sizeof(buffer), 0);
            if (count <= 0) break;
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
                if (frame.type == mprpc::RpcFrameType::kCancel)
                {
                    saw_cancel = true;
                    break;
                }
                if (frame.type != mprpc::RpcFrameType::kRequest) continue;
                ++requests;
                if (requests <= 2)
                    assert(SendAll(fd, SuccessResponse(frame.request_id)));
            }
        }
        ::shutdown(fd, SHUT_RDWR);
        ::close(fd);
        ::close(listen_fd);
    });

    MprpcChannelOptions options;
    options.resolver.reset(new StaticResolver(endpoint));
    fixbug::UserServiceRpc_Stub stub(
        new MprpcChannel(options), google::protobuf::Service::STUB_OWNS_CHANNEL);
    fixbug::LoginRequest request;
    request.set_name("test");
    request.set_pwd("secret");

    fixbug::LoginResponse sync_response;
    MprpcController sync_controller;
    stub.Login(&sync_controller, &request, &sync_response, nullptr);
    assert(!sync_controller.Failed());
    assert(sync_response.sucess());

    fixbug::LoginResponse async_response;
    MprpcController async_controller;
    std::mutex async_mutex;
    std::condition_variable async_condition;
    bool async_completed = false;
    NotifyClosure async_done(&async_mutex, &async_condition, &async_completed);
    stub.Login(&async_controller, &request, &async_response, &async_done);
    {
        std::unique_lock<std::mutex> lock(async_mutex);
        assert(async_condition.wait_for(lock, std::chrono::seconds(2), [&] {
            return async_completed;
        }));
    }
    assert(!async_controller.Failed());
    assert(async_response.sucess());

    fixbug::LoginResponse timeout_response;
    MprpcController timeout_controller;
    timeout_controller.SetTimeout(std::chrono::milliseconds(50));
    stub.Login(&timeout_controller, &request, &timeout_response, nullptr);
    assert(timeout_controller.StatusCode() == mprpc::RPC_STATUS_DEADLINE_EXCEEDED);
    for (int i = 0; i < 100 && !saw_cancel; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    assert(saw_cancel);

    server.join();
    std::cout << "rpc_channel_test passed" << std::endl;
    return 0;
}
