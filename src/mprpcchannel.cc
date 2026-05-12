#include "mprpcchannel.h"
#include "Log/Logging.h"
#include "zookeeperutil.h"
/*
        消息结构定义
    +-----------------+------------------+------------------+
    |   header_size   |     rpc_header   |     args_str     |
    |   4 bytes       |   protobuf序列化  |   protobuf序列化  |
    +-----------------+------------------+------------------+
     header_size：记录消息头的长度
     rpc_header：记录rpc请求的详细信息，包括服务名称、方法名称和参数的长度
     args_str：记录rpc请求参数的字符串
     rpc_header结构
    message RpcHeader
    {
        string service_name = 1; // rpc服务名称
        string method_name = 2;  // rpc方法名称
        uint32 args_size = 3;    // rpc方法参数的字符串长度
    }
*/
void MprpcChannel::CallMethod(const google::protobuf::MethodDescriptor* method,
                            google::protobuf::RpcController* controller,
                            const google::protobuf::Message* request,
                            google::protobuf::Message* response,
                            google::protobuf::Closure* done)
{
    const google::protobuf::ServiceDescriptor* sd = method->service();
    std::string service_name = sd->name();
    std::string method_name = method->name();
    std::string args_str;
    if(!request->SerializeToString(&args_str))
    {
        controller->SetFailed("serialize request args_str failed!");
        return;
    }
    // 定义rpc请求头
    mprpc::RpcHeader rpc_header;
    rpc_header.set_service_name(service_name);
    rpc_header.set_method_name(method_name);
    rpc_header.set_args_size(args_str.size());
    std::string rpc_header_str;
    if(!rpc_header.SerializeToString(&rpc_header_str))
    {
        controller->SetFailed("serialize rpc header failed!");
        return;
    }
    uint32_t header_size =  htonl(rpc_header_str.size());
    std::string send_rpc_str;
    send_rpc_str.insert(0, std::string((char*)&header_size, 4));
    send_rpc_str += rpc_header_str;
    send_rpc_str += args_str;
    //打印消息结构
    std::cout << "============================================" << std::endl;
    std::cout << "header_size: " << ntohl(header_size) << std::endl; 
    std::cout << "rpc_header_str: " << rpc_header_str << std::endl; 
    std::cout << "service_name: " << service_name << std::endl; 
    std::cout << "method_name: " << method_name << std::endl; 
    std::cout << "args_str: " << args_str << std::endl; 
    std::cout << "============================================" << std::endl;

    //std::string ip = MprpcApplication::GetInstance().GetConfig().Load("rpcserverip");
    //std::string port = MprpcApplication::GetInstance().GetConfig().Load("rpcserverport");
    ZkClient zkclient;
    zkclient.Start();
    std::string method_path = "/" + service_name + "/" + method_name;
    std::string host_data = zkclient.GetData(method_path.c_str());
    if (host_data.empty())
    {
        controller->SetFailed(method_path + " is not exist!");
        LOG_ERROR << method_path << " is not exist!";
        return;
    }
    int idx = host_data.find(':');
    if (idx == -1)
    {
        controller->SetFailed(method_path + " address is invalid!");
        LOG_ERROR << method_path << " address is invalid!";
        return;
    }
    std::string ip = host_data.substr(0, idx);
    uint16_t port = stoi(host_data.substr(idx + 1));

    //简单使用tcp编程
    int clientfd = socket(AF_INET, SOCK_STREAM, 0);
    if(clientfd == -1)
    {
        controller->SetFailed("create socket error!");
        LOG_ERROR << "create socket error!";
        return; 
    }

    struct sockaddr_in server_addr;
    server_addr.sin_family = AF_INET;
    server_addr.sin_port = htons(port);
    inet_pton(AF_INET, ip.c_str(), &server_addr.sin_addr);  
    if(connect(clientfd, (struct sockaddr*)&server_addr, sizeof(server_addr)) == -1)
    {
        controller->SetFailed("connect error!");
        LOG_ERROR << "connect error!";
        return; 
    }
    if(send(clientfd, send_rpc_str.c_str(), send_rpc_str.size(), 0) == -1)
    {
        //std::cout << "send error!" << std::endl;
        controller->SetFailed("send error!");
        LOG_ERROR << "send error!";
        close(clientfd);
        return; 
    }
    char buffer[1024] = {0};
    int n = 0;
    std::string recv_str;
    while ((n = recv(clientfd, buffer, sizeof(buffer), 0)) > 0)
    {
        recv_str.append(buffer, n);
    }
    if (n == -1)
    {
        controller->SetFailed("recv error!");
        LOG_ERROR << "recv error!";
        close(clientfd);
        return;
    }
    if (recv_str.empty())
    {
        controller->SetFailed("recv empty response!");
        LOG_ERROR << "recv empty response!";
        close(clientfd);
        return;
    }
    if(!response->ParseFromString(recv_str))
    {
        //std::cout << "parse response failed!" << std::endl;
        controller->SetFailed("parse response failed!");
        LOG_ERROR << "parse response failed!";
        close(clientfd);
        return;
    }
    close(clientfd);
}