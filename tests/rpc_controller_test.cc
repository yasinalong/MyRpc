#include "mprpccontroller.h"

#include <cassert>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <thread>

class FlagClosure : public google::protobuf::Closure
{
public:
    explicit FlagClosure(bool *called) : called_(called) {}
    void Run() override { *called_ = true; }
private:
    bool *called_;
};

class ThrowClosure : public google::protobuf::Closure
{
public:
    void Run() override { throw std::runtime_error("expected callback failure"); }
};

int main()
{
    MprpcController controller;
    controller.SetTimeout(std::chrono::milliseconds(20));
    controller.SetRequestMetadata("trace", "abc");
    controller.SetIdempotent(true);
    controller.BeginCall();
    assert(controller.RemainingTimeoutMs() <= 20);
    assert(controller.RequestMetadata()["trace"] == "abc");
    assert(controller.IsIdempotent());
    std::this_thread::sleep_for(std::chrono::milliseconds(25));
    assert(controller.DeadlineExceeded());

    bool cancelled = false;
    FlagClosure callback(&cancelled);
    controller.NotifyOnCancel(&callback);
    controller.StartCancel();
    assert(cancelled);
    assert(controller.IsCanceled());
    assert(controller.StatusCode() == mprpc::RPC_STATUS_CANCELLED);

    controller.Reset();
    assert(!controller.Failed());
    assert(!controller.IsCanceled());
    assert(controller.StatusCode() == mprpc::RPC_STATUS_OK);

    ThrowClosure throwing_callback;
    bool callback_after_exception = false;
    FlagClosure final_callback(&callback_after_exception);
    controller.NotifyOnCancel(&throwing_callback);
    controller.NotifyOnCancel(&final_callback);
    controller.MarkDeadlineExceeded();
    assert(callback_after_exception);
    assert(controller.StatusCode() == mprpc::RPC_STATUS_DEADLINE_EXCEEDED);
    controller.SetStatus(mprpc::RPC_STATUS_OK);
    assert(controller.StatusCode() == mprpc::RPC_STATUS_DEADLINE_EXCEEDED);
    std::cout << "rpc_controller_test passed" << std::endl;
    return 0;
}
