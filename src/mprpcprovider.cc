#include "mprpcprovider.h"
#include "Log/Logging.h"
#include "zookeeperutil.h"
#include <arpa/inet.h>
#include "TcpConnection.h"
void RpcProvider::NotifyService(google::protobuf::Service* service)
{
    // 这里是发布rpc方法的接口
     ServiceInfo service_info;

    // 获取了服务对象的描述信息
    const google::protobuf::ServiceDescriptor *pserviceDesc = service->GetDescriptor();
    // 获取服务的名字
    std::string service_name = pserviceDesc->name();
    // 获取服务对象service的方法的数量
    int methodCnt = pserviceDesc->method_count();

    std::cout << "service_name:" << service_name << std::endl;

    for (int i=0; i < methodCnt; ++i)
    {
        // 获取了服务对象指定下标的服务方法的描述（抽象描述） UserService   Login
        const google::protobuf::MethodDescriptor* pmethodDesc = pserviceDesc->method(i);
        std::string method_name = pmethodDesc->name();
        service_info.m_methodMap.insert({method_name, pmethodDesc});

        std::cout << "method_name:" << method_name << std::endl;
    }
    service_info.m_service = service;
    m_serviceMap.insert({service_name, service_info});
}


void RpcProvider::Run()
{
    // 这里是启动rpc服务节点，开始提供rpc远程调用服务的接口
    std::string ip = MprpcApplication::GetInstance().GetConfig().Load("rpcserverip");
    std::string port = MprpcApplication::GetInstance().GetConfig().Load("rpcserverport");
    std::cout << "rpc_ip: " << ip << " rpc_port: " << port << std::endl;

    InetAddress addr(static_cast<uint16_t>(std::stoi(port)), ip);
    TcpServer server(&loop_, addr, "RpcProvider");
    server.setConnectionCallback(std::bind(&RpcProvider::OnConnection, this, std::placeholders::_1));
    server.setMessageCallback(std::bind(&RpcProvider::OnMessage, this, std::placeholders::_1, std::placeholders::_2, std::placeholders::_3));
    server.setThreadNum(4);

    ZkClient zkCli;
    zkCli.Start();
    // service_name为永久性节点    method_name为临时性节点
    for (auto &sp : m_serviceMap) 
    {
        // /service_name   /UserServiceRpc
        std::string service_path = "/" + sp.first;
        zkCli.Create(service_path.c_str(), nullptr, 0);
        for (auto &mp : sp.second.m_methodMap)
        {
            // /service_name/method_name   /UserServiceRpc/Login 存储当前这个rpc服务节点主机的ip和port
            std::string method_path = service_path + "/" + mp.first;
            std::string method_path_data = ip + ":" + port;
            // ZOO_EPHEMERAL表示znode是一个临时性节点
            zkCli.Create(method_path.c_str(), method_path_data.c_str(), method_path_data.size(), ZOO_EPHEMERAL);
        }
    }

    
    std::cout<<"RpcProvider start service at " << ip << ":" << port << std::endl;
    server.start();
    loop_.loop();
}

void RpcProvider::OnConnection(const TcpConnectionPtr& conn)
{
    if (!conn->connected())
    {
        // 和rpc client的连接断开了
        conn->shutdown();
    }
}

void RpcProvider::OnMessage(const TcpConnectionPtr& conn,
                            Buffer* buffer,
                            Timestamp receiveTime)
{   
    // 这里是处理rpc client发来的请求的接口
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
    // 1. 先从rpc请求的字符流中读取前4个字节的消息头长度信息
    if (buffer->readableBytes() < 4)
    {
        return;
    }
    // 读取网络字节序的 4 字节 header_size
    int32_t net_header = 0;
    memcpy(&net_header, buffer->peek(), sizeof(net_header));
    uint32_t header_size = static_cast<uint32_t>(ntohl(net_header));
    buffer->retrieve(sizeof(net_header));
    // 2. 根据消息头长度读取消息头数据，并且从消息头数据中反序列化出rpc请求的详细信息
    //bug1:这里的消息头长度读取解析错误，因为我写客户端的时候没有转化为网络字节序
    //，导致服务端解析出来的消息头长度是错误的
    //，解决办法就是在客户端发送消息头长度之前先转化为网络字节序
    if (buffer->readableBytes() < header_size)
    {
        return;
    }
    std::string rpc_header_str = buffer->retrieveAsString(header_size);
    mprpc::RpcHeader rpc_header;
    //bug2：这里出现了解析错误,因为我上面写的是 peekInt32,导致消息头数据没有被取走，导致解析失败

    if (!rpc_header.ParseFromString(rpc_header_str))
    {
        std::cout << "rpc_header_str:" << rpc_header_str << " parse error!" << std::endl;
        LOG_ERROR << "rpc_header_str:" << rpc_header_str << " parse error!";
        return; 
    }
    std::string service_name = rpc_header.service_name();
    std::string method_name = rpc_header.method_name();
    uint32_t args_size = rpc_header.args_size();
    if (buffer->readableBytes() < args_size)
    {
        LOG_ERROR << "args_size: " << args_size << " is not enough!";
        return;
    }
    std::string args_str = buffer->retrieveAsString(args_size);
    std::cout << "============================================" << std::endl;
    std::cout << "header_size: " << header_size << std::endl; 
    std::cout << "rpc_header_str: " << rpc_header_str << std::endl; 
    std::cout << "service_name: " << service_name << std::endl; 
    std::cout << "method_name: " << method_name << std::endl; 
    std::cout << "args_str: " << args_str << std::endl; 
    std::cout << "============================================" << std::endl;
    // 3. 根据rpc请求的详细信息，获取rpc请求的服务名称和方法名称，从而在本地注册好的服务对象中找到这个服务和方法
    auto it = m_serviceMap.find(service_name);
    if (it == m_serviceMap.end())
    {
        std::cout << "service: " << service_name << " is not exist!" << std::endl;
        LOG_ERROR << "service: " << service_name << " is not exist!";
        return; 
    }       
    auto mit = it->second.m_methodMap.find(method_name);
    if (mit == it->second.m_methodMap.end())
    {
        std::cout << "method: " << method_name << " is not exist!" << std::endl;
        LOG_ERROR << "method: " << method_name << " is not exist!";
        return; 
    }
    // 获取service对象和method对象
    google::protobuf::Service *service = it->second.m_service;
    const google::protobuf::MethodDescriptor* method = mit->second;

    //获得传入参数的对象
    google::protobuf::Message *request = service->GetRequestPrototype(method).New();
    if(!request->ParseFromString(args_str))
    {
        std::cout << "request parse error! content:" << args_str << std::endl;
        LOG_ERROR << "request parse error! content: " << args_str;
        return; 
    }
    // 4. 将rpc请求的参数数据反序列化成rpc方法调用的参数对象，并且调用本地rpc方法
    google::protobuf::Message *response = service->GetResponsePrototype(method).New();
    google::protobuf::Closure *done = google::protobuf::NewCallback<RpcProvider, 
                                        const TcpConnectionPtr&, google::protobuf::Message*>
                                        (this, &RpcProvider::SendRpcResponse, conn, response);
    // 在本地调用service对象的method方法来处理rpc请求，method方法的最后一个参数是响应对象的回调，method方法执行完成后会调用这个回调来返回rpc响应结果
    service->CallMethod(method, nullptr, request, response, done);
}


void RpcProvider::SendRpcResponse(const TcpConnectionPtr& conn
                        ,google::protobuf::Message* response_msg)
{
    //很简单的放回rpc响应结果的接口，response_msg是rpc方法处理完成后的响应对象
    std::string response_str;
    if (!response_msg->SerializeToString(&response_str))
    {
        std::cout << "response serialize error!" << std::endl;
        LOG_ERROR << "response serialize error!";
        return; 
    }
    conn->send(response_str);
    conn->shutdown();// 发送完rpc响应后断开连接
}