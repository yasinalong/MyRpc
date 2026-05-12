#ifndef POLLER_H
#define POLLER_H
#include <vector>
#include <unordered_map>
#include "nocopyable.h"
#include "Channel.h"
class Channel;
class EventLoop;
class Poller : public nocopyable
{
public:
   using ChannelList = std::vector<Channel*>;
    Poller(EventLoop *loop);
    virtual ~Poller();

    //映射 epoll_wait，select，poll 等系统调用，返回发生事件的 channel 列表
    virtual Timestamp poll(int timeoutMs, ChannelList *activeChannels) = 0; 
    //更新 channel 的状态
    virtual void updateChannel(Channel *channel) = 0;
    //删除 channel
    virtual void removeChannel(Channel *channel) = 0;

    //判断 channel 是否在 Poller 中
    bool hasChannel(Channel *channel) const;

    static Poller* newDefaultPoller(EventLoop *loop);
protected:
    using ChannelMap = std::unordered_map<int, Channel*>;
    ChannelMap channels_; // key 是 channel 的 fd，value 是 channel 的指针
private:
    EventLoop *ownerLoop_;

};

#endif // POLLER_H