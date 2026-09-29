#ifndef MYMUDUO_CONNECTOR_H
#define MYMUDUO_CONNECTOR_H

#include "InetAddress.h"
#include "nocopyable.h"

#include <atomic>
#include <functional>
#include <memory>
#include <string>

class Channel;
class EventLoop;

class Connector : public nocopyable
{
public:
    using NewConnectionCallback = std::function<void(int)>;
    using ConnectErrorCallback = std::function<void(const std::string &)>;

    Connector(EventLoop *loop, const InetAddress &server_address);
    ~Connector();

    void setNewConnectionCallback(const NewConnectionCallback &callback)
    {
        new_connection_callback_ = callback;
    }
    void setConnectErrorCallback(const ConnectErrorCallback &callback)
    {
        connect_error_callback_ = callback;
    }

    void start();
    void stop();

private:
    enum State {
        kDisconnected,
        kConnecting
    };

    void startInLoop();
    void stopInLoop();
    void connecting(int socket_fd);
    void handleWrite();
    void handleError();
    int removeAndResetChannel();
    void reportError(int error);

    EventLoop *loop_;
    InetAddress server_address_;
    State state_;
    std::atomic_bool connect_requested_;
    std::unique_ptr<Channel> channel_;
    NewConnectionCallback new_connection_callback_;
    ConnectErrorCallback connect_error_callback_;
};

#endif // MYMUDUO_CONNECTOR_H
