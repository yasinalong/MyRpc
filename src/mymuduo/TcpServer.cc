#include "TcpServer.h"
#include "Logging.h"
#include "TcpConnection.h"
#include "Channel.h"
#include "EventLoop.h"
#include "EventLoopThreadPool.h"
#include "TcpConnectionPool.h"
TcpServer::TcpServer(EventLoop *loop, const InetAddress &listenAddr, const std::string &nameArg,Option option)
    : loop_(loop),
      ipport_(listenAddr.toIpPort()),
      name_(nameArg),
      option_(option),
      acceptor_(new Acceptor(loop, listenAddr, option == kReusePort)),
      threadPool_(new EventLoopThreadPool(loop, name_)),
      connectionCallback_(defaultConnectionCallback),
      messageCallback_(defaultMessageCallback),
      started_(0),
      nextConnId_(1)
{
    acceptor_->setNewConnectionCallback(std::bind(&TcpServer::newConnection, this, std::placeholders::_1, std::placeholders::_2));
}
TcpServer::~TcpServer()
{
    LOG_INFO << "TcpServer::~TcpServer [" << name_ << "] destructing";
    for (auto &item : connections_)
    {
        TcpConnectionPtr conn(item.second);
        item.second.reset();//删除智能指针，减少引用计数，触发连接的析构函数
        conn->getLoop()->runInLoop(std::bind(&TcpConnection::connectDestroyed, conn));
    }
}

void TcpServer::setThreadNum(int numThreads)
{
    threadPool_->setThreadNum(numThreads);
}
void TcpServer::start()
{
    //状态修改为已启动，并且只有第一次调用 start() 时才会执行下面的代码
    if (started_.fetch_add(1) == 0)
    {
        threadPool_->start(threadInitCallback_);//启动线程池，创建并启动工作线程
        loop_->runInLoop(std::bind(&Acceptor::listen, acceptor_.get()));//开启监听
        //但是这个时候这个 loop_还没有进入事件循环，所以 listen() 还没有真正执行，等到 loop_ 进入事件循环后，才会执行 listen()，开始监听新连接事件
    }
}
//新链接的读回调函数，负责处理新连接的建立
void TcpServer::newConnection(int sockfd, const InetAddress &peerAddr)
{
    EventLoop *ioLoop = threadPool_->getNextLoop();
    char buf[32];
    snprintf(buf, sizeof buf, ":%s#%d", peerAddr.toIpPort().c_str(), nextConnId_);
    ++nextConnId_;
    std::string connName = name_ + buf;

    LOG_INFO << "TcpServer::newConnection [" << name_ << "] - new connection [" << connName << "] from " << peerAddr.toIpPort();
    sockaddr_in localsock;
    socklen_t socklen = sizeof(localsock);
    if (::getsockname(sockfd, (sockaddr *)&localsock, &socklen) < 0)
    {
        LOG_ERROR << "sockets::getLocalAddr";
    }
    InetAddress localAddr(localsock);

    TcpConnectionPtr conn = TcpConnectionPool::instance().acquire(ioLoop, connName, sockfd, localAddr, peerAddr);
    connections_[connName] = conn;

    conn->setConnectionCallback(connectionCallback_);
    conn->setMessageCallback(messageCallback_);
    conn->setWriteCompleteCallback(writeCompleteCallback_);
    conn->setCloseCallback(std::bind(&TcpServer::removeConnection, this, std::placeholders::_1));
    
    ioLoop->runInLoop(std::bind(&TcpConnection::connectEstablished, conn));//把回调操作放入 ioLoop 中的事件队列，唤醒 ioLoop 处理这个新连接
}


void TcpServer::removeConnection(const TcpConnectionPtr &conn)
{
    loop_->runInLoop(std::bind(&TcpServer::removeConnectionInLoop, this, conn));
}
void TcpServer::removeConnectionInLoop(const TcpConnectionPtr &conn)
{
    LOG_INFO << "TcpServer::removeConnectionInLoop [" << name_ << "] - connection " << conn->name() << " is removed";
    size_t n = connections_.erase(conn->name());
    (void)n;
    //assert(n == 1); // 确保连接确实被删除了
    EventLoop *ioLoop = conn->getLoop();
    ioLoop->queueInLoop(std::bind(&TcpConnection::connectDestroyed, conn));
}
