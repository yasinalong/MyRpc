#ifndef TCPCONNECTION_H
#define TCPCONNECTION_H
#include "nocopyable.h"
#include "Callbacks.h"
#include "InetAddress.h"
#include "Socket.h"
#include "Channel.h"
#include "EventLoop.h"
#include "Buffer.h"
#include "Timestamp.h"
#include <atomic>
#include <memory>
class TcpConnection : public nocopyable, public std::enable_shared_from_this<TcpConnection>
{
public:
    TcpConnection(EventLoop *loop, const std::string &name, int sockfd, const InetAddress &localAddr, const InetAddress &peerAddr);
    ~TcpConnection();

    EventLoop *getLoop() const { return loop_; }
    const std::string &name() const { return name_; }
    const InetAddress &localAddress() const { return localAddr_; }
    const InetAddress &peerAddress() const { return peerAddr_; }
    bool connected() const { return state_ == kConnected; }
    int fd() const { return channel_->fd(); }


    void send(const std::string& buf);
    void sendInLoop(const char* buf,size_t len);

    void shutdown();
    void shutdownInLoop();
    void forceClose();
    //设置各回调函数
    void setConnectionCallback(const ConnectionCallback &cb) { connectionCallback_ = cb; }
    void setMessageCallback(const MessageCallback &cb) { messageCallback_ = cb; }
    void setCloseCallback(const CloseCallback &cb) { closeCallback_ = cb; }
    void setHighWaterMarkCallback(const HightWaterMarkCallback &cb,
                                  size_t highWaterMark = 64U * 1024U * 1024U)
    {
        highWaterMarkCallback_ = cb;
        highWaterMark_ = highWaterMark;
    }
    void setWriteCompleteCallback(const WriteCompleteCallback &cb) { writeCompleteCallback_ = cb; }

    //连接建立
    void connectEstablished();
    //连接销毁
    void connectDestroyed();


private:
    enum StateE { kDisconnected, kConnecting, kConnected, kDisconnecting };
    

    void setState(StateE s) { state_ = s; }
    EventLoop *loop_; // 连接所在线程的事件循环
    const std::string name_; // 连接的名字，唯一
    std::atomic_int state_; // 连接状态

    std::unique_ptr<Socket> socket_; // 连接的 socket
    std::unique_ptr<Channel> channel_; // 连接的 channel
    const InetAddress localAddr_; // 本地地址
    const InetAddress peerAddr_; // 对端地址


    ConnectionCallback connectionCallback_; // 连接回调函数
    MessageCallback messageCallback_; // 消息回调函数
    WriteCompleteCallback writeCompleteCallback_; // 消息发送完成回调函数
    CloseCallback closeCallback_; // 连接关闭回调函数
    HightWaterMarkCallback highWaterMarkCallback_; // 高水位回调函数
    size_t highWaterMark_; // 高水位值

    Buffer inputBuffer_; // 输入缓冲区
    Buffer outputBuffer_; // 输出缓冲区


    void handleRead(Timestamp receiveTime); // 读事件回调函数
    void handleWrite(); // 写事件回调函数
    void handleClose(); // 连接关闭回调函数
    void handleError(); // 错误事件回调函数
};

//两个默认的回调函数
void defaultConnectionCallback(const TcpConnectionPtr &conn);
void defaultMessageCallback(const TcpConnectionPtr &conn, Buffer *buffer, Timestamp receiveTime);

#endif // TCPCONNECTION_H
