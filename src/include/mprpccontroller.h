#ifndef MPRPC_MPRPCCONTROLLER_H
#define MPRPC_MPRPCCONTROLLER_H
#include <google/protobuf/service.h>
#include <string>
class MprpcController : public google::protobuf::RpcController 
{
public:
    MprpcController() = default;
    ~MprpcController() = default;
    void Reset();
    bool Failed() const;
    std::string ErrorText() const;
    void SetFailed(const std::string &reason);

    //不实现的功能
    void StartCancel() {}//不实现取消功能
    bool IsCanceled() const { return false; }//不实现取消功能
    void NotifyOnCancel(google::protobuf::Closure *callback) {}//不实现取消功能
private:
    bool m_failed = false;// RPC调用过程中是否发生了错误
    std::string m_errText;// RPC调用过程中发生错误的错误信息
};

#endif //MPRPC_MPRPCCONTROLLER_H