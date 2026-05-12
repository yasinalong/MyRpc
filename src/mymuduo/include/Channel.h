#ifndef CHANNEL_H
#define CHANNEL_H
#include "nocopyable.h"
#include "Timestamp.h"
#include "EventLoop.h"  
#include <functional>
#include <memory>
class EventLoop;


class Channel : public nocopyable
{
public:
    using EventCallback = std::function<void()>;
    using ReadEventCallback = std::function<void(Timestamp)>;
    Channel(EventLoop *loop, int fd);
    ~Channel();  
    void handleEvent(Timestamp receiveTime);

    //设置回调函数(函数对象直接就使用的移动语义)
    void setReadCallback(ReadEventCallback cb) { readCallback_ = std::move(cb); }
    void setWriteCallback(EventCallback cb) { writeCallback_ = std::move(cb); }
    void setErrorCallback(EventCallback cb) { errorCallback_ = std::move(cb); }
    void setCloseCallback(EventCallback cb) { closeCallback_ = std::move(cb); }

    //防止当 channel 被手动 remove 掉之后，channel 还在执行回调函数
    void tie(const std::shared_ptr<void> &);

    //查看 channel 的状态函数
    int fd() const { return fd_; }
    int events() const { return events_; }
    bool isNoneEvent() const { return events_ == kNoneEvent; }
    bool isWriting() const { return events_ & kWriteEvent; }
    bool isReading() const { return events_ & kReadEvent; }
    EventLoop* ownerLoop() { return loop_; }

    //设置 channel 的状态函数
    void set_revents(int revt) { revents_ = revt; } 
   
    //对事件进行增删操作
    void enableReading() { events_ |= kReadEvent; update(); }
    void disableReading() { events_ &= ~kReadEvent; update(); }
    void enableWriting() { events_ |= kWriteEvent; update(); }
    void disableWriting() { events_ &= ~kWriteEvent; update(); }
    void disableAll() { events_ = kNoneEvent; update(); }

    void remove();

    int index() { return index_; }
    void set_index(int idx) { index_ = idx; }

private:
    static const int kNoneEvent;
    static const int kReadEvent;
    static const int kWriteEvent;

    EventLoop *loop_; // 事件循环
    const int fd_;          // 监听的文件描述符
    int events_;      // 感兴趣的事件
    int revents_;     // 实际发生的事件
    int index_;       // 表示 channel 在 Poller 中的状态，-1 表示新添加的 channel，-2 表示被删除的 channel

    bool tied_;
    std::weak_ptr<void> tie_;
    ReadEventCallback readCallback_; // 读事件回调函数
    EventCallback writeCallback_;    // 写事件回调函数
    EventCallback errorCallback_;    // 错误事件回调函数
    EventCallback closeCallback_;    // 连接关闭事件回调函数

    void update();
    
    //当 channel 被手动 remove 掉之后，channel 还在执行回调函数，这个时候就需要一个 guard 来保护 channel，防止 channel 被销毁了还在执行回调函数
    void handleEventWithGuard(Timestamp receiveTime);
};
#endif // CHANNEL_H