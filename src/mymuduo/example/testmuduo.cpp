#include "muduo/base/Logging.h"
#include "muduo/base/Thread.h"
#include "muduo/net/EventLoop.h"
#include "muduo/net/Buffer.h"
#include "muduo/net/InetAddress.h"
#include "muduo/net/Callbacks.h"
#include "muduo/net/TcpServer.h"
#include <functional>
#include <memory>
#include <string>
#include <iostream>

using namespace muduo::net;

class server
{
public:
    server(EventLoop *loop, const InetAddress &listenAddr)
        : server_(loop, listenAddr, "server")
    {
        server_.setConnectionCallback(std::bind(&server::onConnection, this, std::placeholders::_1));
        server_.setMessageCallback(std::bind(&server::onMessage, this, std::placeholders::_1, std::placeholders::_2, std::placeholders::_3));
        server_.setThreadNum(7);
        muduo::Logger::setLogLevel(muduo::Logger::LogLevel::WARN);
    }
    void start()
    {
        server_.start();
    }
private:
    void onConnection(const TcpConnectionPtr &conn) 
    {
        if (conn->connected())
        {
            LOG_INFO << "onConnection: new connection [" << conn->name() << "] from " << conn->peerAddress().toIpPort();
        }
        else
        {
            LOG_INFO << "onConnection: connection [" << conn->name() << "] is down";
        }
    }
    void onMessage(const TcpConnectionPtr &conn, Buffer *buf, muduo::Timestamp receiveTime)
    {
        (void)receiveTime;
        std::string msg(buf->retrieveAllAsString());
        conn->send(msg);
    }
    TcpServer server_;
    EventLoop *loop_;
};

int main()
{
    EventLoop loop;

    muduo::net::InetAddress listenAddr("192.168.31.200", 8888);
    server srv(&loop, listenAddr);
    srv.start();
    loop.loop();
    return 0;
}