#ifndef TCPSERVER_H
#define TCPSERVER_H
#include "nocopyable.h"
#include "Callbacks.h"
#include "EventLoop.h"
#include "Buffer.h"
#include "InetAddress.h"
#include "Acceptor.h"
#include "EventLoopThreadPool.h"
#include <string>
#include <cstdint>
#include <memory>
#include <atomic>
#include <unordered_map>
class TcpServer : public nocopyable
{
public:
    using ThreadInitCallback = std::function<void(EventLoop *)>;
    using ConnectionMap = std::unordered_map<std::string, TcpConnectionPtr>;
    enum Option
    {
        kNoReusePort, // 默认值，表示不使用端口复用
        kReusePort,   // 表示使用端口复用
    };

private:
    EventLoop *loop_;
    const std::string ipport_;
    const std::string name_;
    std::unique_ptr<Acceptor> acceptor_;              // 运行在主线程，负责监听新连接事件
    std::unique_ptr<EventLoopThreadPool> threadPool_; // 线程池，负责处理连接事件

    ConnectionCallback connectionCallback_;       // 有新连接时的回调函数
    MessageCallback messageCallback_;             // 有读写事件时的回调函数
    WriteCompleteCallback writeCompleteCallback_; // 消息发送完成后的回调函数
    ThreadInitCallback threadInitCallback_;       // 线程初始化回调函数

    void removeConnection(const TcpConnectionPtr &conn); // 处理连接关闭的回调函数
    void removeConnectionInLoop(const TcpConnectionPtr &conn);
    void newConnection(int sockfd, const InetAddress &peerAddr); // 处理新连接的回调函数

    std::atomic_int started_; // 服务器是否已启动

    std::uint64_t nextConnId_;  // 下一个连接的 id
    ConnectionMap connections_; // 保存所有连接的 map，key 是连接的 name，value 是连接的智能指针
    Option option_;             // 服务器选项

public:
    TcpServer(EventLoop *loop, const InetAddress &listenAddr, const std::string &nameArg, Option option = kNoReusePort);
    ~TcpServer();

    // 设置回调函数
    void setThreadInitCallback(const ThreadInitCallback &cb) { threadInitCallback_ = cb; }
    void setConnectionCallback(const ConnectionCallback &cb) { connectionCallback_ = cb; }
    void setMessageCallback(const MessageCallback &cb) { messageCallback_ = cb; }
    void setWriteCompleteCallback(const WriteCompleteCallback &cb) { writeCompleteCallback_ = cb; }

    void setThreadNum(int numThreads);

    void start();
    void stopAccepting();
    void closeAllConnections();
    void stop();
};

#endif // TCPSERVER_H
