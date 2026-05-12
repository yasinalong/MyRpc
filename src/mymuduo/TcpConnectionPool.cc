#include "TcpConnectionPool.h"

#include <algorithm>
#include <new>
#include <stdexcept>
#include <mutex>

TcpConnectionPool &TcpConnectionPool::instance()
{
    static TcpConnectionPool *pool = new TcpConnectionPool();
    return *pool;
}

TcpConnectionPool::TcpConnectionPool()
    : initialCapacity_(0),
      maxCapacity_(0),
      keepFree_(0),
      inUse_(0)
{
}

TcpConnectionPool::~TcpConnectionPool() = default;

void TcpConnectionPool::configure(std::size_t initialCapacity, std::size_t maxCapacity, std::size_t keepFree)
{
    std::lock_guard<std::mutex> lock(mutex_);

    if (maxCapacity != 0 && maxCapacity < initialCapacity)
    {
        maxCapacity = initialCapacity;
    }
    if (keepFree > initialCapacity)
    {
        keepFree = initialCapacity;
    }

    initialCapacity_ = initialCapacity;
    maxCapacity_ = maxCapacity;
    keepFree_ = keepFree;

    while (slots_.size() < initialCapacity_)
    {
        Slot *slot = createSlotUnlocked();
        freeSlots_.push_back(slot);
    }

    trimUnlocked(keepFree_);
}

void TcpConnectionPool::reserve(std::size_t count)
{
    std::lock_guard<std::mutex> lock(mutex_);

    if (maxCapacity_ != 0 && count > maxCapacity_)
    {
        count = maxCapacity_;
    }

    if (count > initialCapacity_)
    {
        initialCapacity_ = count;
        if (keepFree_ > initialCapacity_)
        {
            keepFree_ = initialCapacity_;
        }
    }

    while (slots_.size() < count)
    {
        Slot *slot = createSlotUnlocked();
        freeSlots_.push_back(slot);
    }
}

void TcpConnectionPool::shrinkToFit(std::size_t keepFree)
{
    std::lock_guard<std::mutex> lock(mutex_);

    keepFree_ = keepFree > initialCapacity_ ? initialCapacity_ : keepFree;
    trimUnlocked(keepFree_);
}

TcpConnectionPtr TcpConnectionPool::acquire(EventLoop *loop,
                                           const std::string &name,
                                           int sockfd,
                                           const InetAddress &localAddr,
                                           const InetAddress &peerAddr)
{
    std::lock_guard<std::mutex> lock(mutex_);

    Slot *slot = nullptr;

    if (!freeSlots_.empty())
    {
        slot = freeSlots_.back();
        freeSlots_.pop_back();
        ++inUse_;
    }
    else
    {
        if (maxCapacity_ != 0 && slots_.size() >= maxCapacity_)
        {
            throw std::bad_alloc();
        }

        slot = createSlotUnlocked();
        ++inUse_;
    }

    TcpConnection *connection = nullptr;
    try
    {
        connection = new (&slot->storage) TcpConnection(loop, name, sockfd, localAddr, peerAddr);
    }
    catch (...)
    {
        freeSlots_.push_back(slot);
        if (inUse_ > 0)
        {
            --inUse_;
        }
        throw;
    }

    return TcpConnectionPtr(connection, [this, slot](TcpConnection *ptr) {
        if (ptr == nullptr)
        {
            return;
        }
        ptr->~TcpConnection();
        recycle(slot);
    });
}

std::size_t TcpConnectionPool::capacity() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return slots_.size();
}

std::size_t TcpConnectionPool::freeCount() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return freeSlots_.size();
}

std::size_t TcpConnectionPool::inUseCount() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return inUse_;
}

std::size_t TcpConnectionPool::initialCapacity() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return initialCapacity_;
}

std::size_t TcpConnectionPool::maxCapacity() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return maxCapacity_;
}

TcpConnectionPool::Slot *TcpConnectionPool::createSlotUnlocked()
{
    std::unique_ptr<Slot> slot(new Slot());
    Slot *rawSlot = slot.get();
    slots_.push_back(std::move(slot));
    return rawSlot;
}

void TcpConnectionPool::recycle(Slot *slot)
{
    std::lock_guard<std::mutex> lock(mutex_);

    freeSlots_.push_back(slot);
    if (inUse_ > 0)
    {
        --inUse_;
    }

    if (freeSlots_.size() > keepFree_ && slots_.size() > initialCapacity_)
    {
        trimUnlocked(keepFree_);
    }
}

void TcpConnectionPool::trimUnlocked(std::size_t keepFree)
{
    if (keepFree > initialCapacity_)
    {
        keepFree = initialCapacity_;
    }

    while (freeSlots_.size() > keepFree && slots_.size() > initialCapacity_)
    {
        Slot *slot = freeSlots_.back();
        freeSlots_.pop_back();

        auto it = std::find_if(slots_.begin(), slots_.end(), [slot](const std::unique_ptr<Slot> &candidate) {
            return candidate.get() == slot;
        });

        if (it == slots_.end())
        {
            continue;
        }

        slots_.erase(it);
    }
}