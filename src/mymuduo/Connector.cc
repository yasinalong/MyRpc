#include "Connector.h"

#include "Channel.h"
#include "EventLoop.h"
#include "Logging.h"

#include <cerrno>
#include <cstring>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>

namespace {

int CreateNonblockingSocket()
{
    return ::socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, IPPROTO_TCP);
}

int SocketError(int socket_fd)
{
    int value = 0;
    socklen_t length = sizeof(value);
    if (::getsockopt(socket_fd, SOL_SOCKET, SO_ERROR, &value, &length) < 0)
        return errno;
    return value;
}

} // namespace

Connector::Connector(EventLoop *loop, const InetAddress &server_address)
    : loop_(loop),
      server_address_(server_address),
      state_(kDisconnected),
      connect_requested_(false)
{
}

Connector::~Connector()
{
    if (channel_)
    {
        channel_->disableAll();
        channel_->remove();
        ::close(channel_->fd());
    }
}

void Connector::start()
{
    connect_requested_.store(true);
    loop_->runInLoop(std::bind(&Connector::startInLoop, this));
}

void Connector::stop()
{
    connect_requested_.store(false);
    loop_->runInLoop(std::bind(&Connector::stopInLoop, this));
}

void Connector::startInLoop()
{
    if (!connect_requested_.load() || state_ == kConnecting) return;
    const int socket_fd = CreateNonblockingSocket();
    if (socket_fd < 0)
    {
        reportError(errno);
        return;
    }
    int enabled = 1;
    ::setsockopt(socket_fd, IPPROTO_TCP, TCP_NODELAY, &enabled, sizeof(enabled));
    ::setsockopt(socket_fd, SOL_SOCKET, SO_KEEPALIVE, &enabled, sizeof(enabled));
#ifdef SO_NOSIGPIPE
    ::setsockopt(socket_fd, SOL_SOCKET, SO_NOSIGPIPE, &enabled, sizeof(enabled));
#endif

    const int result = ::connect(
        socket_fd,
        reinterpret_cast<const sockaddr *>(server_address_.getSockAddr()),
        sizeof(sockaddr_in));
    const int saved_errno = result == 0 ? 0 : errno;
    switch (saved_errno)
    {
    case 0:
    case EINPROGRESS:
    case EINTR:
    case EISCONN:
        connecting(socket_fd);
        break;
    default:
        ::close(socket_fd);
        reportError(saved_errno);
        break;
    }
}

void Connector::stopInLoop()
{
    connect_requested_.store(false);
    if (state_ == kConnecting)
    {
        const int socket_fd = removeAndResetChannel();
        ::close(socket_fd);
    }
}

void Connector::connecting(int socket_fd)
{
    state_ = kConnecting;
    channel_.reset(new Channel(loop_, socket_fd));
    channel_->setWriteCallback(std::bind(&Connector::handleWrite, this));
    channel_->setErrorCallback(std::bind(&Connector::handleError, this));
    channel_->enableWriting();
}

void Connector::handleWrite()
{
    if (state_ != kConnecting) return;
    const int socket_fd = removeAndResetChannel();
    const int error = SocketError(socket_fd);
    if (error != 0)
    {
        ::close(socket_fd);
        reportError(error);
        return;
    }
    if (!connect_requested_.load())
    {
        ::close(socket_fd);
        return;
    }
    if (new_connection_callback_)
        new_connection_callback_(socket_fd);
    else
        ::close(socket_fd);
}

void Connector::handleError()
{
    if (state_ != kConnecting) return;
    const int socket_fd = removeAndResetChannel();
    const int error = SocketError(socket_fd);
    ::close(socket_fd);
    reportError(error == 0 ? ECONNREFUSED : error);
}

int Connector::removeAndResetChannel()
{
    const int socket_fd = channel_->fd();
    channel_->disableAll();
    channel_->remove();
    channel_.reset();
    state_ = kDisconnected;
    return socket_fd;
}

void Connector::reportError(int error)
{
    state_ = kDisconnected;
    const std::string message = std::strerror(error);
    LOG_ERROR << "Connector endpoint=" << server_address_.toIpPort()
              << " error=" << message;
    if (connect_error_callback_) connect_error_callback_(message);
}
