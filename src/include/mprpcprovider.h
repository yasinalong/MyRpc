#ifndef MPRPCPROVIDER_H
#define MPRPCPROVIDER_H
#include "TcpServer.h"
#include "EventLoop.h"
#include <google/protobuf/service.h>
#include <google/protobuf/descriptor.h>
#include <google/protobuf/message.h>
#include "Log/Logging.h"
#include <iostream>
#include <functional>
#include <unordered_map>
#include "mprpcapplication.h"
#include "user.pb.h"
#include "rpcheader.pb.h"
class RpcProvider
{
public:
    // 发布rpc方法的接口
    void NotifyService(google::protobuf::Service* service);
    void Run();
private:
    EventLoop loop_;
    // service服务类型信息
    struct ServiceInfo
    {
        google::protobuf::Service *m_service; // 保存服务对象
        std::unordered_map<std::string, const google::protobuf::MethodDescriptor*> m_methodMap; // 保存服务方法
    };
    // 存储注册成功的服务对象和其服务方法的所有信息
    std::unordered_map<std::string, ServiceInfo> m_serviceMap;

    void OnConnection(const TcpConnectionPtr& conn);
    void OnMessage(const TcpConnectionPtr& conn,
                   Buffer* buffer,
                   Timestamp receiveTime);
    void SendRpcResponse(const TcpConnectionPtr& conn
                        ,google::protobuf::Message* response_msg);
};
#endif // MPRPCPROVIDER_H