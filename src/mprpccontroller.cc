#include "mprpccontroller.h"

#include "Log/Logging.h"

#include <exception>

namespace {

void RunCancelCallbacks(
    const std::vector<google::protobuf::Closure *> &callbacks)
{
    for (google::protobuf::Closure *callback : callbacks)
    {
        if (callback == nullptr) continue;
        try
        {
            callback->Run();
        }
        catch (const std::exception &exception)
        {
            LOG_ERROR << "cancel callback failed: " << exception.what();
        }
        catch (...)
        {
            LOG_ERROR << "cancel callback failed: unknown";
        }
    }
}

} // namespace

MprpcController::MprpcController()
    : failed_(false),
      cancelled_(false),
      idempotent_(false),
      status_(mprpc::RPC_STATUS_OK),
      timeout_(std::chrono::milliseconds(3000)),
      deadline_started_(false)
{
}

void MprpcController::Reset()
{
    std::lock_guard<std::mutex> lock(mutex_);
    failed_ = false;
    cancelled_ = false;
    idempotent_ = false;
    error_text_.clear();
    status_ = mprpc::RPC_STATUS_OK;
    timeout_ = std::chrono::milliseconds(3000);
    deadline_started_ = false;
    request_metadata_.clear();
    response_metadata_.clear();
    cancel_callbacks_.clear();
}

void MprpcController::SetFailed(const std::string &reason)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (cancelled_ &&
        (status_ == mprpc::RPC_STATUS_CANCELLED ||
         status_ == mprpc::RPC_STATUS_DEADLINE_EXCEEDED))
        return;
    failed_ = true;
    error_text_ = reason;
    if (status_ == mprpc::RPC_STATUS_OK)
    {
        status_ = mprpc::RPC_STATUS_UNKNOWN;
    }
}

bool MprpcController::Failed() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return failed_;
}

std::string MprpcController::ErrorText() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return error_text_;
}

void MprpcController::StartCancel()
{
    std::vector<google::protobuf::Closure *> callbacks;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (cancelled_)
        {
            return;
        }
        cancelled_ = true;
        failed_ = true;
        status_ = mprpc::RPC_STATUS_CANCELLED;
        error_text_ = "RPC cancelled";
        callbacks.swap(cancel_callbacks_);
    }
    RunCancelCallbacks(callbacks);
}

void MprpcController::MarkDeadlineExceeded()
{
    std::vector<google::protobuf::Closure *> callbacks;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (cancelled_)
        {
            return;
        }
        cancelled_ = true;
        failed_ = true;
        status_ = mprpc::RPC_STATUS_DEADLINE_EXCEEDED;
        error_text_ = "RPC deadline exceeded";
        callbacks.swap(cancel_callbacks_);
    }
    RunCancelCallbacks(callbacks);
}

bool MprpcController::IsCanceled() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return cancelled_;
}

void MprpcController::NotifyOnCancel(google::protobuf::Closure *callback)
{
    bool run_now = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (cancelled_)
        {
            run_now = true;
        }
        else if (callback != nullptr)
        {
            cancel_callbacks_.push_back(callback);
        }
    }
    if (run_now && callback != nullptr)
        RunCancelCallbacks(
            std::vector<google::protobuf::Closure *>(1, callback));
}

void MprpcController::SetTimeout(std::chrono::milliseconds timeout)
{
    if (timeout.count() <= 0) timeout = std::chrono::milliseconds(1);
    std::lock_guard<std::mutex> lock(mutex_);
    timeout_ = timeout;
    if (deadline_started_)
    {
        deadline_ = std::chrono::steady_clock::now() + timeout_;
    }
}

std::chrono::milliseconds MprpcController::Timeout() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return timeout_;
}

void MprpcController::BeginCall()
{
    std::lock_guard<std::mutex> lock(mutex_);
    deadline_ = std::chrono::steady_clock::now() + timeout_;
    deadline_started_ = true;
}

bool MprpcController::DeadlineExceeded() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return deadline_started_ && std::chrono::steady_clock::now() >= deadline_;
}

std::uint32_t MprpcController::RemainingTimeoutMs() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (!deadline_started_)
    {
        return static_cast<std::uint32_t>(timeout_.count());
    }
    const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
        deadline_ - std::chrono::steady_clock::now());
    return remaining.count() > 0 ? static_cast<std::uint32_t>(remaining.count()) : 0U;
}

void MprpcController::SetStatus(mprpc::RpcStatusCode status, const std::string &message)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (cancelled_ &&
        (status_ == mprpc::RPC_STATUS_CANCELLED ||
         status_ == mprpc::RPC_STATUS_DEADLINE_EXCEEDED))
        return;
    if (!mprpc::RpcStatusCode_IsValid(static_cast<int>(status)))
        status = mprpc::RPC_STATUS_UNKNOWN;
    status_ = status;
    failed_ = status != mprpc::RPC_STATUS_OK;
    error_text_ = message;
}

mprpc::RpcStatusCode MprpcController::StatusCode() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return status_;
}

void MprpcController::SetRequestMetadata(const std::string &key, const std::string &value)
{
    std::lock_guard<std::mutex> lock(mutex_);
    request_metadata_[key] = value;
}

mprpc::Metadata MprpcController::RequestMetadata() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return request_metadata_;
}

void MprpcController::SetResponseMetadata(const mprpc::Metadata &metadata)
{
    std::lock_guard<std::mutex> lock(mutex_);
    response_metadata_ = metadata;
}

mprpc::Metadata MprpcController::ResponseMetadata() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return response_metadata_;
}

void MprpcController::SetIdempotent(bool idempotent)
{
    std::lock_guard<std::mutex> lock(mutex_);
    idempotent_ = idempotent;
}

bool MprpcController::IsIdempotent() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return idempotent_;
}
