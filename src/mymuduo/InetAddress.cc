#include "InetAddress.h"
#include <arpa/inet.h>
#include <string.h>
#include <stdio.h>
#include <iostream>

InetAddress::InetAddress(uint16_t port, std::string ip)
{
    memset(&addr_, 0, sizeof(addr_));
    addr_.sin_family = AF_INET;
    inet_pton(AF_INET, ip.c_str(), &addr_.sin_addr);
    addr_.sin_port = htons(port);
}
std::string InetAddress::toIp() const
{
    char buf[INET_ADDRSTRLEN] = {0};
    inet_ntop(AF_INET, &addr_.sin_addr, buf, sizeof(buf));
    return std::string(buf);
}
uint16_t InetAddress::toPort() const
{
    return ntohs(addr_.sin_port);
}
std::string InetAddress::toIpPort() const
{
    char buf[INET_ADDRSTRLEN + 6] = {0}; // 6 for port number and colon
    inet_ntop(AF_INET, &addr_.sin_addr, buf, sizeof(buf));
    size_t len = strlen(buf);
    snprintf(buf + len, sizeof(buf) - len, ":%u", ntohs(addr_.sin_port));
    return std::string(buf);
}

// int main()
// {
//     InetAddress addr(8000);
//     std::cout << "IP: " << addr.toIp() << std::endl;
//     std::cout << "Port: " << addr.toPort() << std::endl;
//     std::cout << "IP:Port: " << addr.toIpPort() << std::endl;
//     return 0;   
// }