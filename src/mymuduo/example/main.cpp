#include "TcpServer.h"
#include "EventLoop.h"
#include "TcpConnection.h"
#include "Logging.h"
#include <memory>
#include <string>
#include <iostream>
class server
{
public:
    server(EventLoop *loop, const InetAddress &listenAddr)
        : server_(loop, listenAddr, "server")
    {
        server_.setConnectionCallback(std::bind(&server::onConnection, this, std::placeholders::_1));
        server_.setMessageCallback(std::bind(&server::onMessage, this, std::placeholders::_1, std::placeholders::_2, std::placeholders::_3));
        server_.setThreadNum(7);
        Logger::setLogLevel(Logger::LogLevel::WARN);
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
            LOG_INFO << "onConnection: connection [" << conn->name() << "] is UP";
            // LOG_INFO("onConnection: connection [%s] is UP", conn->name().c_str()); --- IGNORE ---
        }
        else
        {
            LOG_INFO << "onConnection: connection [" << conn->name() << "] is DOWN";
            // LOG_INFO("onConnection: connection [%s] is DOWN", conn->name().c_str()); --- IGNORE ---
        }
    }
    void onMessage(const TcpConnectionPtr &conn, Buffer *buf, Timestamp receiveTime)
    {
        std::string msg(buf->retrieveAllAsString());
        conn->send(msg);
    }
    TcpServer server_;
    EventLoop *loop_;
};

int main()
{
    EventLoop loop;

    InetAddress listenAddr(8888,"192.168.31.200");
    server srv(&loop, listenAddr);
    srv.start();
    loop.loop();
    return 0;
}
// g++ -O2 -std=c++17 main.cpp -o  main -I../include -I../include/Log  -L../lib -lpthread -lmymuduo
//export LD_LIBRARY_PATH=../lib:$LD_LIBRARY_PATH