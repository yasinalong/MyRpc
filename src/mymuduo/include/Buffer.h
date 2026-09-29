#ifndef BUFFER_H
#define BUFFER_H
#include <vector>
#include <string>
#include <algorithm>
#include <sys/types.h>
class Buffer
{
public:
    static const size_t kCheapPrepend = 8;   // 预留的 prepend 空间大小
    static const size_t kInitialSize = 1024; // 初始缓冲区大小
    explicit Buffer(size_t initialSize = kInitialSize)
        : buffer_(kCheapPrepend + initialSize), readIndex_(kCheapPrepend), writeIndex_(kCheapPrepend) {}

    //获取可读字节数
    size_t readableBytes() const { return writeIndex_ - readIndex_; } // 可读字节数
    //获取可写字节数
    size_t writableBytes() const { return buffer_.size() - writeIndex_; } // 可写字节数
    //获取可预留字节数
    size_t prependableBytes() const { return readIndex_; } // 可预留字节数

    char*beginWrite() { return begin() + writeIndex_; } // 获取可写数据的起始地址
    const char* beginWrite() const { return begin() + writeIndex_; } // 获取可写数据的起始地址（常量版本）

    char* peek() { return begin() + readIndex_; } // 获取可读数据的起始地址
    const char* peek() const { return begin() + readIndex_; } // 获取可读数据的起始地址
    
    //重置指针
    void retrieve(size_t len)
    {
        if (len < readableBytes())
        {
            readIndex_ += len; // 只移动读指针
        }
        else
        {
            retrieveAll(); // 移动读指针到初始位置
        }
    }
    //重置读写指针
    void retrieveAll() { readIndex_ = writeIndex_ = kCheapPrepend; } // 重置读写指针
    // 获取指定长度的可读数据并转换为字符串
    std::string retrieveAsString(size_t len)
    {
        std::string result(peek(), len); // 获取指定长度的可读数据并转换为字符串
        retrieve(len); // 移动读指针
        return result;
    }
    // 获取所有可读数据并转换为字符串
    std::string retrieveAllAsString()
    {
        return retrieveAsString(readableBytes()); // 获取所有可读数据并转换为字符串
    }

    //确认有足够的可写空间，如果没有就扩容缓冲区
    void ensureWritableBytes(size_t len)
    {
        if (writableBytes() < len)
        {
            makeSpace(len); // 扩容缓冲区
        }
    }

    //写入数据到缓冲区
    void append(const char *data, size_t len)
    {
        ensureWritableBytes(len); // 确保有足够的可写空间
        std::copy(data, data + len, beginWrite()); // 将数据写入缓冲区
        writeIndex_ += len; // 更新写指针
    }

    ssize_t readFd(int fd, int *savedErrno); // 从文件描述符 fd 中读取数据到缓冲区中，并返回读取的字节数，如果发生错误则将错误码保存到 savedErrno 中
    ssize_t writeFd(int fd, int *savedErrno); // 将缓冲区中的数据写入文件描述符 fd 中，并返回写入的字节数，如果发生错误则将错误码保存到 savedErrno 中
private:
    char* begin() { return &*buffer_.begin(); } // 获取缓冲区起始地址
    const char* begin() const { return &*buffer_.begin(); } // 获取缓冲区起始地址（常量版本）
    //扩容缓冲区
    void makeSpace(size_t len)
    {
        // 如果可写空间不足以容纳新数据，并且预留空间加上可写空间也不足以容纳新数据，则需要扩容缓冲区
        if (writableBytes() + prependableBytes() < len + kCheapPrepend)
        {
            buffer_.resize(writeIndex_ + len); // 扩容缓冲区
        }
        else
        {
            size_t readable = readableBytes(); // 可读字节数
            std::copy(begin() + readIndex_, begin() + writeIndex_, begin() + kCheapPrepend); // 将可读数据移动到预留空间
            readIndex_ = kCheapPrepend; // 更新读指针
            writeIndex_ = readIndex_ + readable; // 更新写指针
        }
    }
private:
    /*虽然上面很对操作都是裸指针操作，但是使用 vector 的好处是自动管理内存 ，和方便扩容*/
    std::vector<char> buffer_; // 缓冲区
    size_t readIndex_;         // 读指针
    size_t writeIndex_;        // 写指针
};
#endif // BUFFER_H
