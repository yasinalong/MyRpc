#include <iostream>
#include "mprpcapplication.h"
#include "mprpcchannel.h"
#include "user.pb.h"
#include "mprpccontroller.h"

int main(int argc, char **argv)
{
    MprpcApplication::Init(argc, argv);

    fixbug::UserServiceRpc_Stub stub(
        new MprpcChannel(), google::protobuf::Service::STUB_OWNS_CHANNEL);
    fixbug::LoginRequest request;

    request.set_name("zhang san");
    request.set_pwd("123456");

    fixbug::LoginResponse response;
    MprpcController controller;
    stub.Login(&controller, &request, &response, nullptr);
    if (controller.Failed())
    {
        std::cout << "rpc login failed: " << controller.ErrorText() << std::endl;
        return 0;
    }
    else
    {
        if (response.result().errcode() == 0)
        {
            std::cout << "rpc login response success: " << response.sucess() << std::endl;
        }
        else
        {
            std::cout << "rpc login response failed, errcode: " << response.result().errcode()
                      << " errmsg: " << response.result().errmsg() << std::endl;
        }
    }
    return 0;
}
