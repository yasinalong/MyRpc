#include "Socket.h"
#include <unistd.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <netinet/tcp.h>
#include <string.h>
#include "Logging.h"
#include <fcntl.h>
Socket::~Socket()
{
    ::close(sockfd_);
}

void Socket::bindAddress(const InetAddress &addr)
{
    if (bind(sockfd_, (sockaddr *)addr.getSockAddr(), sizeof(sockaddr_in)) == -1)
    {
        LOG_FATAL << "bind sockfd:" << sockfd_ << " fail";
    }
}

void Socket::listen()
{
    if (::listen(sockfd_, 1024) == -1)
    {
        LOG_FATAL << "listen sockfd:" << sockfd_ << " fail";
    }
}
int Socket::accept(InetAddress *peeraddr)
{
    sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    socklen_t addrlen = sizeof(addr);
#ifdef __linux__
    int connfd = ::accept4(sockfd_, (sockaddr *)&addr, &addrlen,
                           SOCK_NONBLOCK | SOCK_CLOEXEC);
#else
    int connfd = ::accept(sockfd_, (sockaddr *)&addr, &addrlen);
#endif
    if (connfd >= 0)
    {
        peeraddr->setSockAddr(addr);
#ifndef __linux__
        setNonBlockAndCloseOnExec(connfd);
#endif
    }
    return connfd;
}
void Socket::shutdownWrite()
{
    if (::shutdown(sockfd_, SHUT_WR) == -1)
    {
        LOG_ERROR << "shutdownWrite error : " << strerror(errno);
    }
}

void Socket::setTcpNoDelay(bool on)
{
    int optval = on ? 1 : 0;
    ::setsockopt(sockfd_, IPPROTO_TCP, TCP_NODELAY, &optval, sizeof(optval));
}
void Socket::setReuseAddr(bool on)
{
    int optval = on ? 1 : 0;
    ::setsockopt(sockfd_, SOL_SOCKET, SO_REUSEADDR, &optval, sizeof(optval));
}
void Socket::setReusePort(bool on)
{
    int optval = on ? 1 : 0;
    ::setsockopt(sockfd_, SOL_SOCKET, SO_REUSEPORT, &optval, sizeof(optval));
}
void Socket::setKeepAlive(bool on)
{
    int optval = on ? 1 : 0;
    ::setsockopt(sockfd_, SOL_SOCKET, SO_KEEPALIVE, &optval, sizeof(optval));
}

void Socket::setNonBlockAndCloseOnExec()
{
    setNonBlockAndCloseOnExec(sockfd_);
}

void Socket::setNonBlockAndCloseOnExec(int fd)
{
    int flags = ::fcntl(fd, F_GETFL, 0);
    flags |= O_NONBLOCK;
    ::fcntl(fd, F_SETFL, flags);

    flags = ::fcntl(fd, F_GETFD, 0);
    flags |= FD_CLOEXEC;//当执行 exec 函数时，自动关闭这个文件描述符
    ::fcntl(fd, F_SETFD, flags);
}
