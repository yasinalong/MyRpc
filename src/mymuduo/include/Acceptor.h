#ifndef ACCEPTOR_H
#define ACCEPTOR_H
#include "nocopyable.h"
#include "InetAddress.h"
#include "Socket.h"
#include "Channel.h"
#include <functional>
class EventLoop;
class Acceptor : public nocopyable
{
public:
    using NewConnectionCallback = std::function<void(int sockfd, const InetAddress &)>;
    Acceptor(EventLoop *loop, const InetAddress &listenAddr, bool reuseport);
    ~Acceptor();
    void listen();
    void stop();
    bool listening() const { return listening_; }
    void setNewConnectionCallback(const NewConnectionCallback &cb)
    {
        newConnectionCallback_ = cb;
    }

private:
    void handleRead();
    EventLoop *loop_;
    Socket acceptSocket_;                       // 监听套接字，负责接受新连接
    Channel acceptChannel_;
    NewConnectionCallback newConnectionCallback_;
    bool listening_;
};
#endif // ACCEPTOR_H
