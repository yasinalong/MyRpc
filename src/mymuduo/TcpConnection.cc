#include "TcpConnection.h"
#include "Logging.h"

TcpConnection::TcpConnection(EventLoop *loop, const std::string &name, int sockfd, const InetAddress &localAddr, const InetAddress &peerAddr)
    : loop_(loop), name_(name), state_(kConnecting), socket_(new Socket(sockfd)), channel_(new Channel(loop, sockfd)), localAddr_(localAddr), peerAddr_(peerAddr), highWaterMark_(64 * 1024 * 1024)
{
    channel_->setReadCallback(std::bind(&TcpConnection::handleRead, this, std::placeholders::_1));
    channel_->setWriteCallback(std::bind(&TcpConnection::handleWrite, this));
    channel_->setCloseCallback(std::bind(&TcpConnection::handleClose, this));
    channel_->setErrorCallback(std::bind(&TcpConnection::handleError, this));
    LOG_INFO << "TcpConnection[" << name_ << "] - new connection from " << peerAddr_.toIpPort();
    //LOG_INFO("TcpConnection[%s] - new connection from %s", name_.c_str(), peerAddr_.toIpPort().c_str());
}
TcpConnection::~TcpConnection()
{
    LOG_INFO << "TcpConnection[" << name_ << "] - connection at fd " << socket_->fd() << " is destructed";
}



void TcpConnection::handleRead(Timestamp receiveTime)
{
    int savedErrno = 0;
    ssize_t n = inputBuffer_.readFd(channel_->fd(), &savedErrno);
    if (n > 0)
    {
        if (messageCallback_)
            messageCallback_(shared_from_this(), &inputBuffer_, receiveTime);
    }
    else if (n == 0)
    {
        handleClose();
    }
    else
    {
        errno = savedErrno;
        if (savedErrno == EAGAIN || savedErrno == EWOULDBLOCK ||
            savedErrno == EINTR)
            return;
        LOG_ERROR << "TcpConnection::handleRead";
        handleError();
    }
}

void TcpConnection::handleWrite()
{
    if (channel_->isWriting())
    {
        int savedErrno = 0;
        ssize_t n = outputBuffer_.writeFd(channel_->fd(), &savedErrno);
        if (n >= 0)
        {
            if (outputBuffer_.readableBytes() == 0)
            {
                /*
                表示已经处理完所有的待发送数据了，所以就可以把 channel 的写事件给关闭掉了
                否着 epoll 会一直因为可写一直被唤醒
                */
                channel_->disableWriting();
                if (writeCompleteCallback_)
                {
                    /*
                    这里有一个疑问就是把用户给的回调函数写到 queue 中去，然后在 loop 被唤醒的时候再去处理
                    但是我觉得在这里直接执行用户给的回调函数也是可以的，因为这个时候我们已经在 loop 所在线程中了
                    所以直接执行用户给的回调函数也是安全的，不需要把用户给的回调函数放到 queue 中去处理
                    */
                    loop_->queueInLoop(std::bind(writeCompleteCallback_, shared_from_this()));
                }
            }
            if (state_ == kDisconnecting)
            {
                shutdownInLoop();
            }
        }
        else
        {
            if (savedErrno != EAGAIN && savedErrno != EWOULDBLOCK &&
                savedErrno != EINTR)
            {
                errno = savedErrno;
                LOG_ERROR << "TcpConnection::handleWrite";
                if (savedErrno == EPIPE || savedErrno == ECONNRESET)
                    handleClose();
            }
        }
    }
    else
    {
        LOG_ERROR << "TcpConnection fd=" << channel_->fd() << " is down, no more writing";
    }
}

void TcpConnection::handleClose()
{
    // assert(state_ == kConnected || state_ == kDisconnecting);
    if (state_ == kConnected || state_ == kDisconnecting)
    {
        setState(kDisconnected);
        channel_->disableAll();
        const TcpConnectionPtr self = shared_from_this();
        CloseCallback cb = closeCallback_;
        if (cb)
            cb(self);
        else
            connectDestroyed();
    }
}
void TcpConnection::handleError()
{
    int optval;
    socklen_t optlen = sizeof(optval);
    int err = 0;
    if (::getsockopt(channel_->fd(), SOL_SOCKET, SO_ERROR, &optval, &optlen) < 0)
    {
        err = errno;
    }
    else
    {
        err = optval;
    }

    LOG_ERROR << "TcpConnection::handleError [" << name_ << "] - SO_ERROR = " << err;
    handleClose();
}


void TcpConnection::send(const std::string &buf)
{
    if (state_ == kConnected)
    {
        if (loop_->isInLoopThread())
        {
            sendInLoop(buf.c_str(), buf.size());
        }
        else
        {
            const TcpConnectionPtr self = shared_from_this();
            loop_->runInLoop([self, buf] {
                self->sendInLoop(buf.data(), buf.size());
            });
        }
    }
}

void TcpConnection::sendInLoop(const char *buf, size_t len)
{
    ssize_t nwrote = 0;
    size_t remaining = len;
    bool faultError = false;

    if (state_ == kDisconnected)
    {
        LOG_ERROR << "TcpConnection::sendInLoop - disconnected, give up writing";
        return;
    }

    //如果 outputBuffer_ 中没有待发送的数据，那么就直接把数据发送出去
    if (!channel_->isWriting() && outputBuffer_.readableBytes() == 0)
    {
#ifdef MSG_NOSIGNAL
        nwrote = ::send(channel_->fd(), buf, len, MSG_NOSIGNAL);
#else
        nwrote = ::send(channel_->fd(), buf, len, 0);
#endif
        if (nwrote >= 0)
        {
            remaining = len - nwrote;
            //为什么这里已经发生完了所有的待发送数据了，还要把用户给的回调函数放到 queue 中去处理呢？
            //我觉得在这里直接执行用户给的回调函数也是可以的，因为这个时候我们已经在 loop 所在线程中了，所以直接执行用户给的回调函数也是安全的，不需要把用户给的回调函数放到 queue 中去处理
            if (remaining == 0 && writeCompleteCallback_)
            {
                loop_->queueInLoop(std::bind(writeCompleteCallback_, shared_from_this()));
            }
        }
        else
        {
            nwrote = 0;
            if (errno != EWOULDBLOCK)
            {
                LOG_ERROR << "TcpConnection::sendInLoop";
                if (errno == EPIPE || errno == ECONNRESET) // SIGPIPE 事件
                {
                    faultError = true;
                }
            }
        }
    }

    if (!faultError && remaining > 0)
    {
        const size_t oldLength = outputBuffer_.readableBytes();
        const size_t newLength = oldLength + remaining;
        // 只在缓冲区从水位线以下跨越到水位线以上时通知一次。
        if (newLength >= highWaterMark_ &&
            oldLength < highWaterMark_ &&
            highWaterMarkCallback_)
        {
            loop_->queueInLoop(
                std::bind(highWaterMarkCallback_, shared_from_this(), newLength));
        }
        outputBuffer_.append(buf + nwrote, remaining);
        if (!channel_->isWriting())
        {
            channel_->enableWriting();
        }
    }
}

//连接成功建立
void TcpConnection::connectEstablished()
{
    setState(kConnected);
    channel_->tie(shared_from_this());
    channel_->enableReading();

    //执行用户给的回调函数，通知用户连接已经建立了
    if (connectionCallback_) connectionCallback_(shared_from_this());
}

void TcpConnection::connectDestroyed()
{
    // assert(state_ == kConnected || state_ == kDisconnecting);
    if (state_ == kConnected || state_ == kDisconnecting)
    {
        setState(kDisconnected);
        channel_->disableAll();
        if (connectionCallback_) connectionCallback_(shared_from_this());
    }
    channel_->remove();
}

void TcpConnection::shutdown()
{
    if (state_ == kConnected)
    {
        setState(kDisconnecting);
        const TcpConnectionPtr self = shared_from_this();
        loop_->runInLoop([self] { self->shutdownInLoop(); });
    }
}

void TcpConnection::shutdownInLoop()
{
    if (!channel_->isWriting())
    {
        socket_->shutdownWrite();
    }
}

void TcpConnection::forceClose()
{
    const TcpConnectionPtr self = shared_from_this();
    loop_->runInLoop([self] {
        if (self->state_ == kConnected || self->state_ == kDisconnecting)
            self->handleClose();
    });
}


void defaultConnectionCallback(const TcpConnectionPtr &conn)
{
    LOG_INFO << "DefaultConnectionCallback: " << conn->peerAddress().toIpPort() << " -> " << conn->localAddress().toIpPort() << " is " << (conn->connected() ? "UP" : "DOWN");
}
void defaultMessageCallback(const TcpConnectionPtr &conn, Buffer *buffer, Timestamp receiveTime)
{
    (void)receiveTime;
    LOG_INFO << "DefaultMessageCallback: received " << buffer->readableBytes() << " bytes from connection " << conn->name();
    buffer->retrieveAll();
}
