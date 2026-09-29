#include "user.pb.h"    
#include "mprpcapplication.h"
#include "mprpcprovider.h"
#include <iostream>
#include <google/protobuf/service.h>
#include <google/protobuf/descriptor.h>
#include <google/protobuf/message.h>
#include "Log/Logging.h"
class UserService : public fixbug::UserServiceRpc 
{
public:
    bool Login(std::string name, std::string pwd)
    {
        (void)pwd;
        std::cout << "doing local service: Login" << std::endl;
        std::cout << "name:" << name << std::endl;
        return false;
    }
    void Login(::google::protobuf::RpcController* controller,
                       const ::fixbug::LoginRequest* request,
                       ::fixbug::LoginResponse* response,
                       ::google::protobuf::Closure* done)
    {
        (void)controller;
        // 直接从request对象中获取请求数据
        std::string name = request->name();
        std::string pwd = request->pwd();

        // 本地业务逻辑
        bool login_result = Login(name, pwd);

        fixbug::ResultCode *code = response->mutable_result();
        code->set_errcode(0);
        code->set_errmsg("");
        response->set_sucess(login_result);
        done->Run();
    }
};

int main(int argc, char **argv)
{
    LOG_INFO << "first log message: " << 123;
    LOG_ERROR << "first error message: " << 456;
    MprpcApplication::Init(argc, argv);

    RpcProvider provider;
    UserService service;
    provider.NotifyService(&service);
    provider.Run();
    return 0;   
}
