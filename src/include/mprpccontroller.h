#ifndef MPRPC_MPRPCCONTROLLER_H
#define MPRPC_MPRPCCONTROLLER_H
#include "rpcgovernance.h"
#include <google/protobuf/service.h>
#include <chrono>
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <vector>

class MprpcController : public google::protobuf::RpcController 
{
public:
    MprpcController();
    ~MprpcController() = default;
    void Reset();
    bool Failed() const;
    std::string ErrorText() const;
    void SetFailed(const std::string &reason);

    void StartCancel();
    void MarkDeadlineExceeded();
    bool IsCanceled() const;
    void NotifyOnCancel(google::protobuf::Closure *callback);

    void SetTimeout(std::chrono::milliseconds timeout);
    std::chrono::milliseconds Timeout() const;
    void BeginCall();
    bool DeadlineExceeded() const;
    std::uint32_t RemainingTimeoutMs() const;

    void SetStatus(mprpc::RpcStatusCode status, const std::string &message = "");
    mprpc::RpcStatusCode StatusCode() const;

    void SetRequestMetadata(const std::string &key, const std::string &value);
    mprpc::Metadata RequestMetadata() const;
    void SetResponseMetadata(const mprpc::Metadata &metadata);
    mprpc::Metadata ResponseMetadata() const;

    void SetIdempotent(bool idempotent);
    bool IsIdempotent() const;

private:
    mutable std::mutex mutex_;
    bool failed_;
    bool cancelled_;
    bool idempotent_;
    std::string error_text_;
    mprpc::RpcStatusCode status_;
    std::chrono::milliseconds timeout_;
    std::chrono::steady_clock::time_point deadline_;
    bool deadline_started_;
    mprpc::Metadata request_metadata_;
    mprpc::Metadata response_metadata_;
    std::vector<google::protobuf::Closure *> cancel_callbacks_;
};

#endif //MPRPC_MPRPCCONTROLLER_H
