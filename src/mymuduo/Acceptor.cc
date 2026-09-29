#include "Acceptor.h"
#include "Logging.h"
#include <unistd.h>
//创建一个非阻塞的 io
static int createNonblocking()
{
    int sockfd = ::socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, IPPROTO_TCP);
    if (sockfd < 0)
    {
        LOG_FATAL << "socket create error : " << strerror(errno);
    }
    return sockfd;
}

Acceptor::Acceptor(EventLoop *loop, const InetAddress &listenAddr, bool reuseport)
    : loop_(loop),
      acceptSocket_(createNonblocking()),
      acceptChannel_(loop, acceptSocket_.fd()),
      listening_(false)
{
    acceptSocket_.setReuseAddr(true);
    acceptSocket_.setReusePort(reuseport);
    acceptSocket_.bindAddress(listenAddr);
    acceptChannel_.setReadCallback(std::bind(&Acceptor::handleRead, this));
}

Acceptor::~Acceptor()
{
    acceptChannel_.disableAll();
    acceptChannel_.remove();
}

void Acceptor::listen()
{
    listening_ = true;
    acceptSocket_.listen();
    acceptChannel_.enableReading();//监听新连接事件，这个时候加入到poller中，poller就会监听这个 acceptChannel_ 的读事件，当有新连接到来时，poller 就会通知 acceptChannel_ 进行处理
}

void Acceptor::stop()
{
    if (!listening_)
    {
        return;
    }
    listening_ = false;
    acceptChannel_.disableReading();
}
void Acceptor::handleRead()
{
    InetAddress peerAddr;
    int connfd = acceptSocket_.accept(&peerAddr);
    if (connfd >= 0)
    {
        if (newConnectionCallback_)
        {
            newConnectionCallback_(connfd, peerAddr);
        }
        else
        {
            ::close(connfd);
        }
    }
    else
    {
        LOG_ERROR << "in Acceptor::handleRead";
        if (errno == EMFILE)
        {
            LOG_ERROR << "sockfd reached limit";
        }
    }
}
