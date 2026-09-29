#include "Buffer.h"
#include <unistd.h>
#include <sys/socket.h>
#include <sys/uio.h>
ssize_t Buffer::readFd(int fd, int *savedErrno)
{
    char extrabuf[65536]; // 64KB 的临时缓冲区
    struct iovec vec[2];
    const size_t writable = writableBytes(); // 可写字节数
    vec[0].iov_base = begin() + writeIndex_; // 第一个 iovec 指向缓冲区的可写部分
    vec[0].iov_len = writable;
    vec[1].iov_base = extrabuf; // 第二个 iovec 指向临时缓冲区
    vec[1].iov_len = sizeof(extrabuf);
    const int iovcnt = (writable < sizeof(extrabuf)) ? 2 : 1; // 如果可写空间不足以容纳 extrabuf，则使用两个 iovec，否则只使用一个 iovec
    const ssize_t n = ::readv(fd, vec, iovcnt);               // 使用 readv 从 fd 中读取数据到 vec 中
    if (n < 0)
    {
        *savedErrno = errno; // 如果发生错误，则将错误码保存到 savedErrno 中
    }
    else if (static_cast<size_t>(n) <= writable)
    {
        writeIndex_ += n; // 如果读取的数据量小于等于可写空间，则直接更新写指针
    }
    else
    {
        writeIndex_ = buffer_.size();   // 如果读取的数据量大于可写空间，则先将可写空间填满
        append(extrabuf, n - writable); // 然后将剩余的数据写入缓冲区
    }
    return n; // 返回读取的字节数
}
ssize_t Buffer::writeFd(int fd, int *savedErrno)
{
    ssize_t n = 0;
    size_t readable = readableBytes(); // 可读字节数
    if (readable > 0)
    {
#ifdef MSG_NOSIGNAL
        n = ::send(fd, peek(), readable, MSG_NOSIGNAL);//用于防止在发送数据时，客户端关闭连接导致服务器进程收到 SIGPIPE 信号而终止进程
#else
        n = ::send(fd, peek(), readable, 0);
#endif
        if (n < 0)
        {
            *savedErrno = errno; // 如果发生错误，则将错误码保存到 savedErrno 中
        }
        else
        {
            retrieve(static_cast<size_t>(n)); // 如果写入成功，则移动读指针
        }
    }
    return n; // 返回写入的字节数
}
