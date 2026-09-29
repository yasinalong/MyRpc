#include "TcpClient.h"

#include "Connector.h"
#include "EventLoop.h"
#include "Logging.h"
#include "TcpConnection.h"

#include <cstdio>
#include <condition_variable>
#include <cstring>
#include <sys/socket.h>

TcpClient::TcpClient(EventLoop *loop,
                     const InetAddress &server_address,
                     const std::string &name)
    : loop_(loop),
      server_address_(server_address),
      name_(name),
      connector_(new Connector(loop, server_address)),
      connection_callback_(defaultConnectionCallback),
      message_callback_(defaultMessageCallback),
      high_water_mark_(64U * 1024U * 1024U),
      next_connection_id_(1)
{
    connector_->setNewConnectionCallback(
        std::bind(&TcpClient::newConnection, this, std::placeholders::_1));
}

TcpClient::~TcpClient()
{
    stop();
}

void TcpClient::connect()
{
    connector_->start();
}

void TcpClient::disconnect()
{
    const TcpConnectionPtr current = connection();
    if (current) current->shutdown();
}

void TcpClient::stop()
{
    if (loop_->isInLoopThread())
    {
        stopInLoop();
        return;
    }
    std::mutex wait_mutex;
    std::condition_variable condition;
    bool stopped = false;
    loop_->queueInLoop([this, &wait_mutex, &condition, &stopped] {
        stopInLoop();
        {
            std::lock_guard<std::mutex> lock(wait_mutex);
            stopped = true;
        }
        condition.notify_one();
    });
    std::unique_lock<std::mutex> lock(wait_mutex);
    condition.wait(lock, [&stopped] { return stopped; });
}

void TcpClient::stopInLoop()
{
    connector_->stop();
    TcpConnectionPtr current;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        current.swap(connection_);
    }
    if (current)
    {
        current->setCloseCallback(CloseCallback());
        current->setConnectionCallback(ConnectionCallback());
        current->connectDestroyed();
    }
}

TcpConnectionPtr TcpClient::connection() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return connection_;
}

bool TcpClient::connected() const
{
    const TcpConnectionPtr current = connection();
    return current && current->connected();
}

void TcpClient::setConnectErrorCallback(const ConnectErrorCallback &callback)
{
    connector_->setConnectErrorCallback(callback);
}

void TcpClient::newConnection(int socket_fd)
{
    sockaddr_in local;
    socklen_t local_length = sizeof(local);
    std::memset(&local, 0, sizeof(local));
    if (::getsockname(socket_fd,
                      reinterpret_cast<sockaddr *>(&local),
                      &local_length) < 0)
    {
        LOG_ERROR << "TcpClient getsockname failed";
    }
    char suffix[32];
    std::snprintf(suffix, sizeof(suffix), "#%d", next_connection_id_++);
    const TcpConnectionPtr connection(new TcpConnection(
        loop_,
        name_ + suffix,
        socket_fd,
        InetAddress(local),
        server_address_));
    connection->setConnectionCallback(connection_callback_);
    connection->setMessageCallback(message_callback_);
    connection->setWriteCompleteCallback(write_complete_callback_);
    connection->setHighWaterMarkCallback(high_water_mark_callback_, high_water_mark_);
    connection->setCloseCallback(
        std::bind(&TcpClient::removeConnection, this, std::placeholders::_1));
    {
        std::lock_guard<std::mutex> lock(mutex_);
        connection_ = connection;
    }
    connection->connectEstablished();
}

void TcpClient::removeConnection(const TcpConnectionPtr &connection)
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (connection_ == connection) connection_.reset();
    }
    connection->connectDestroyed();
}
