#ifndef MPRPCCHANNEL_H
#define MPRPCCHANNEL_H
#include <google/protobuf/service.h>
#include <google/protobuf/message.h>
#include <string>
#include <iostream>

#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include "rpcheader.pb.h"
#include "mprpcapplication.h"
#include "mprpccontroller.h"
class MprpcChannel : public google::protobuf::RpcChannel
{
public:
    void CallMethod(const google::protobuf::MethodDescriptor* method,
                            google::protobuf::RpcController* controller,
                            const google::protobuf::Message* request,
                            google::protobuf::Message* response,
                            google::protobuf::Closure* done);
};

#endif // MPRPCCHANNEL_H