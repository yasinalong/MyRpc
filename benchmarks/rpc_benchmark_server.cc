#include "Log/Logging.h"
#include "mprpcapplication.h"
#include "mprpcprovider.h"
#include "rpcgovernance.h"
#include "user.pb.h"

#include <memory>
#include <string>

namespace {

class BenchmarkRegistry : public mprpc::Registry
{
public:
    bool Register(const mprpc::ServiceInstance &, std::string *) override
    {
        return true;
    }

    void Unregister(const mprpc::ServiceInstance &) override {}
};

class BenchmarkUserService : public fixbug::UserServiceRpc
{
public:
    void Login(google::protobuf::RpcController *,
               const fixbug::LoginRequest *,
               fixbug::LoginResponse *response,
               google::protobuf::Closure *done) override
    {
        fixbug::ResultCode *result = response->mutable_result();
        result->set_errcode(0);
        result->set_errmsg("");
        response->set_sucess(true);
        done->Run();
    }
};

} // namespace

int main(int argc, char **argv)
{
    MprpcApplication::Init(argc, argv);
    Logger::setLogLevel(Logger::WARN);
    BenchmarkUserService service;
    RpcProvider provider;
    provider.SetRegistry(
        std::shared_ptr<mprpc::Registry>(new BenchmarkRegistry()));
    provider.NotifyService(&service);
    provider.Run();
    return 0;
}
