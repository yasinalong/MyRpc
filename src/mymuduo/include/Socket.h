#ifndef SOCKET_H
#define SOCKET_H
#include "nocopyable.h"
#include "InetAddress.h"

class Socket : public nocopyable
{
public:
    Socket(int sockfd) : sockfd_(sockfd) {};
    ~Socket();
    //返回一个 fd
    int fd() const { return sockfd_; }
    // 绑定地址
    void bindAddress(const InetAddress &addr);
    // 监听
    void listen();
    // 接受连接，返回一个新的 fd，并且将对方的地址保存在 peeraddr 中
    int accept(InetAddress *peeraddr);
    // 关闭写端，发送FIN包，表示连接结束，但仍然可以接收数据
    void shutdownWrite();

    //设置 TCP_NODELAY，禁用 Nagle 算法
    void setTcpNoDelay(bool on);
    //设置地址重用
    void setReuseAddr(bool on);
    //设置端口重用
    void setReusePort(bool on);
    //设置 keep-alive
    void setKeepAlive(bool on);
    //设置非阻塞
    void setNonBlockAndCloseOnExec();
private:
    static void setNonBlockAndCloseOnExec(int fd);
    int sockfd_;
};
#endif // SOCKET_H
