#include "mprpcapplication.h"
#include "mprpcchannel.h"
#include "mprpccontroller.h"
#include "rpcgovernance.h"
#include "user.pb.h"
#include "Log/Logging.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace {

class StaticResolver : public mprpc::Resolver
{
public:
    explicit StaticResolver(const std::string &endpoint)
        : endpoint_(endpoint) {}

    std::vector<mprpc::ServiceInstance> Resolve(
        const std::string &service,
        std::string *) override
    {
        mprpc::ServiceInstance instance;
        instance.id = "benchmark";
        instance.service = service;
        instance.endpoint = endpoint_;
        instance.version = "v2";
        return std::vector<mprpc::ServiceInstance>(1, instance);
    }

    void Watch(const std::string &, const UpdateCallback &) override {}

private:
    std::string endpoint_;
};

std::size_t IterationCount()
{
    const char *configured = std::getenv("MPRPC_BENCH_ITERATIONS");
    if (configured == nullptr) return 10000;
    const long parsed = std::strtol(configured, nullptr, 10);
    return parsed > 0 ? static_cast<std::size_t>(parsed) : 10000;
}

double Percentile(const std::vector<double> &sorted, double percentile)
{
    if (sorted.empty()) return 0.0;
    const double rank = percentile * static_cast<double>(sorted.size());
    const std::size_t index = static_cast<std::size_t>(
        std::max(0.0, std::ceil(rank) - 1.0));
    return sorted[std::min(index, sorted.size() - 1)];
}

bool Invoke(fixbug::UserServiceRpc_Stub *stub,
            const fixbug::LoginRequest &request,
            double *latency_ms)
{
    fixbug::LoginResponse response;
    MprpcController controller;
    controller.SetTimeout(std::chrono::milliseconds(3000));
    const std::chrono::steady_clock::time_point started =
        std::chrono::steady_clock::now();
    stub->Login(&controller, &request, &response, nullptr);
    const std::chrono::microseconds elapsed =
        std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - started);
    *latency_ms = elapsed.count() / 1000.0;
    return !controller.Failed();
}

} // namespace

int main(int argc, char **argv)
{
    MprpcApplication::Init(argc, argv);
    Logger::setLogLevel(Logger::WARN);

    const std::shared_ptr<mprpc::InMemoryMetricsSink> metrics(
        new mprpc::InMemoryMetricsSink());
    MprpcChannelOptions options;
    options.metrics = metrics;
    const char *static_endpoint = std::getenv("MPRPC_BENCH_ENDPOINT");
    if (static_endpoint != nullptr && *static_endpoint != '\0')
        options.resolver.reset(new StaticResolver(static_endpoint));
    fixbug::UserServiceRpc_Stub stub(
        new MprpcChannel(options), google::protobuf::Service::STUB_OWNS_CHANNEL);

    fixbug::LoginRequest request;
    request.set_name("benchmark");
    request.set_pwd("benchmark");

    const std::size_t warmup_count = 100;
    for (std::size_t i = 0; i < warmup_count; ++i)
    {
        double ignored = 0.0;
        if (!Invoke(&stub, request, &ignored))
        {
            std::cerr << "warmup RPC failed at iteration " << i << std::endl;
            return 1;
        }
    }

    const std::size_t iterations = IterationCount();
    std::vector<double> latencies;
    latencies.reserve(iterations);
    const std::chrono::steady_clock::time_point benchmark_started =
        std::chrono::steady_clock::now();
    for (std::size_t i = 0; i < iterations; ++i)
    {
        double latency_ms = 0.0;
        if (!Invoke(&stub, request, &latency_ms))
        {
            std::cerr << "RPC failed at iteration " << i << std::endl;
            return 1;
        }
        latencies.push_back(latency_ms);
    }
    const double total_seconds =
        std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - benchmark_started).count() / 1000000.0;
    std::sort(latencies.begin(), latencies.end());

    const std::map<std::string, std::uint64_t> counters = metrics->Counters();
    const auto connections = counters.find("transport.connect_success");
    const std::uint64_t connection_count =
        connections == counters.end() ? 0 : connections->second;

    std::cout << std::fixed << std::setprecision(3)
              << "iterations=" << iterations << '\n'
              << "connections=" << connection_count << '\n'
              << "throughput_qps=" << iterations / total_seconds << '\n'
              << "p50_ms=" << Percentile(latencies, 0.50) << '\n'
              << "p95_ms=" << Percentile(latencies, 0.95) << '\n'
              << "p99_ms=" << Percentile(latencies, 0.99) << std::endl;
    return connection_count == 1 ? 0 : 2;
}
