#ifndef INETADDRESS_H
#define INETADDRESS_H
#include <string>
#include <netinet/in.h>
class InetAddress
{
public:
    explicit InetAddress(uint16_t port = 0, std::string ip = "127.0.0.1");
    explicit InetAddress(const sockaddr_in &addr) : addr_(addr) {}
    std::string toIp() const;
    uint16_t toPort() const;
    std::string toIpPort() const;
    const sockaddr_in *getSockAddr() const { return &addr_; }
    void setSockAddr(const sockaddr_in &addr) { addr_ = addr; }

private:
    sockaddr_in addr_;
};

#endif // INETADDRESS_H