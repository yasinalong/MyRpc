#ifndef EPOLLPOLLER_H
#define EPOLLPOLLER_H
#include <sys/epoll.h>
#include "Poller.h"
#include "EventLoop.h"
#include "Channel.h"
#include "Timestamp.h"
class EpollPoller : public Poller
{
public:
    using Eventlist = std::vector<epoll_event>;
public:
    EpollPoller(EventLoop *loop);
    ~EpollPoller() override;

    //映射 epoll_wait 
    Timestamp poll(int timeoutMs, ChannelList *activeChannels) override;
    //映射 epoll_ctl
    void updateChannel(Channel *channel) override;
    //映射 epoll_ctl
    void removeChannel(Channel *channel) override;
private:
    static const int kInitEventListSize = 16; //初始事件列表大小
    void fillActiveChannels(int numEvents, ChannelList *activeChannels) const;//将发生事件的 channel 填充到 activeChannels 中
    void update(int operation, Channel *channel); //对 channel 进行增删改操作   
    int epollfd_; // epoll 文件描述符
    Eventlist events_; // epoll 事件列表
};

#endif // EPOLLPOLLER_H