#ifndef TCPCONNECTIONPOOL_H
#define TCPCONNECTIONPOOL_H

#include "TcpConnection.h"

#include <cstddef>
#include <memory>
#include <mutex>
#include <type_traits>
#include <vector>

class TcpConnectionPool : public nocopyable
{
public:
    static TcpConnectionPool &instance();

    // 配置池参数
    void configure(std::size_t initialCapacity, std::size_t maxCapacity = 0, std::size_t keepFree = 0);
    // 预分配连接对象
    void reserve(std::size_t count);
    // 调整池大小，保持 keepFree 个空闲连接
    void shrinkToFit(std::size_t keepFree = 0);

    // 获取连接对象，参数与 TcpConnection 构造函数相同
    TcpConnectionPtr acquire(EventLoop *loop,
                             const std::string &name,
                             int sockfd,
                             const InetAddress &localAddr,
                             const InetAddress &peerAddr);
    // 获取池全部容量
    std::size_t capacity() const;
    // 获取空闲连接数量
    std::size_t freeCount() const;
    // 获取正在使用的连接数量
    std::size_t inUseCount() const;
    // 获取初始池容量
    std::size_t initialCapacity() const;
    // 获取最大池容量
    std::size_t maxCapacity() const;

private:
    struct Slot
    {
        typename std::aligned_storage<sizeof(TcpConnection), alignof(TcpConnection)>::type storage; // 原地存储 TcpConnection 对象的内存
    };

    TcpConnectionPool();
    ~TcpConnectionPool();

    Slot *createSlotUnlocked();// 创建一个新的槽位，必须在持有 mutex_ 锁的情况下调用
    void recycle(Slot *slot);// 回收一个槽位，必须在持有 mutex_ 锁的情况下调用
    void trimUnlocked(std::size_t keepFree); // 调整池大小，保持 keepFree 个空闲连接

    std::vector<std::unique_ptr<Slot>> slots_; // 所有槽位的集合
    std::vector<Slot *> freeSlots_;            // 当前空闲槽位的集合
    std::size_t initialCapacity_;              // 初始池容量
    std::size_t maxCapacity_;                  // 最大池容量，0 表示无限制
    std::size_t keepFree_;                     // 保持的空闲连接数量
    std::size_t inUse_;                        // 当前正在使用的连接数量
    mutable std::mutex mutex_;
};

#endif // TCPCONNECTIONPOOL_H