#ifndef MYMUDUO_TCPCLIENT_H
#define MYMUDUO_TCPCLIENT_H

#include "Callbacks.h"
#include "InetAddress.h"
#include "nocopyable.h"

#include <functional>
#include <memory>
#include <mutex>
#include <string>

class Connector;
class EventLoop;

class TcpClient : public nocopyable
{
public:
    using ConnectErrorCallback = std::function<void(const std::string &)>;

    TcpClient(EventLoop *loop,
              const InetAddress &server_address,
              const std::string &name);
    ~TcpClient();

    void connect();
    void disconnect();
    void stop();

    TcpConnectionPtr connection() const;
    bool connected() const;

    void setConnectionCallback(const ConnectionCallback &callback)
    {
        connection_callback_ = callback;
    }
    void setMessageCallback(const MessageCallback &callback)
    {
        message_callback_ = callback;
    }
    void setWriteCompleteCallback(const WriteCompleteCallback &callback)
    {
        write_complete_callback_ = callback;
    }
    void setHighWaterMarkCallback(const HightWaterMarkCallback &callback,
                                  std::size_t high_water_mark)
    {
        high_water_mark_callback_ = callback;
        high_water_mark_ = high_water_mark;
    }
    void setConnectErrorCallback(const ConnectErrorCallback &callback);

private:
    void stopInLoop();
    void newConnection(int socket_fd);
    void removeConnection(const TcpConnectionPtr &connection);

    EventLoop *loop_;
    InetAddress server_address_;
    std::string name_;
    std::unique_ptr<Connector> connector_;
    ConnectionCallback connection_callback_;
    MessageCallback message_callback_;
    WriteCompleteCallback write_complete_callback_;
    HightWaterMarkCallback high_water_mark_callback_;
    std::size_t high_water_mark_;
    mutable std::mutex mutex_;
    TcpConnectionPtr connection_;
    int next_connection_id_;
};

#endif // MYMUDUO_TCPCLIENT_H
