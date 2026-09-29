#ifndef ZOOKEEPERUTIL_H
#define ZOOKEEPERUTIL_H

#ifndef THREADED
#define THREADED
#endif
#include <zookeeper/zookeeper.h>

#include "rpcgovernance.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

class ZkClient
{
public:
    using ChildrenChangedCallback = std::function<void(const std::string &)>;

    ZkClient();
    ~ZkClient();

    bool Start(std::string *error = nullptr);
    bool IsConnected() const;
    std::uint64_t SessionGeneration() const;

    bool Create(const char *path,
                const char *data,
                int datalen,
                int state = 0,
                std::string *error = nullptr);
    bool EnsurePath(const std::string &path, std::string *error = nullptr);
    bool Delete(const std::string &path);
    std::string GetData(const char *path, std::string *error = nullptr);
    std::vector<std::string> GetChildren(const std::string &path,
                                         bool watch,
                                         std::string *error = nullptr);
    void WatchChildren(const std::string &path,
                       const ChildrenChangedCallback &callback);

private:
    static void SessionWatcher(zhandle_t *zh,
                               int type,
                               int state,
                               const char *path,
                               void *watcher_context);
    static void ChildrenWatcher(zhandle_t *zh,
                                int type,
                                int state,
                                const char *path,
                                void *watcher_context);

    void HandleSessionEvent(int state);
    void HandleChildrenEvent(const std::string &path);
    bool EnsureConnected(std::string *error);

    mutable std::mutex mutex_;
    // Serializes zhandle use against zookeeper_close during reconnect and
    // destruction. ZooKeeper's threaded client is safe for concurrent calls,
    // but a handle must not be closed underneath an in-flight operation.
    mutable std::mutex operation_mutex_;
    std::condition_variable connected_condition_;
    zhandle_t *handle_;
    bool connected_;
    bool starting_;
    std::uint64_t session_generation_;
    std::map<std::string, ChildrenChangedCallback> child_watchers_;
};

namespace mprpc {

class ZkRegistry : public Registry {
public:
    ZkRegistry();
    ~ZkRegistry() override;

    bool Register(const ServiceInstance &instance, std::string *error) override;
    void Unregister(const ServiceInstance &instance) override;

private:
    bool RegisterOnce(const ServiceInstance &instance, std::string *error);
    void RecoveryLoop();

    std::shared_ptr<ZkClient> client_;
    std::mutex mutex_;
    std::map<std::string, ServiceInstance> registered_;
    std::uint64_t observed_generation_;
    std::atomic_bool stopping_;
    std::thread recovery_thread_;
};

class ZkServiceResolver : public Resolver {
public:
    explicit ZkServiceResolver(
        std::chrono::milliseconds stale_ttl =
            std::chrono::milliseconds(60000));
    ~ZkServiceResolver() override;

    std::vector<ServiceInstance> Resolve(const std::string &service,
                                         std::string *error) override;
    void Watch(const std::string &service, const UpdateCallback &callback) override;

private:
    void MarkDirty(const std::string &service);
    std::vector<ServiceInstance> Refresh(const std::string &service,
                                         std::string *error);
    void RefreshLoop();

    std::shared_ptr<ZkClient> client_;
    std::mutex mutex_;
    std::condition_variable condition_;
    std::map<std::string, std::vector<ServiceInstance>> snapshots_;
    std::map<std::string, std::chrono::steady_clock::time_point>
        last_successful_refresh_;
    std::map<std::string, std::vector<UpdateCallback>> callbacks_;
    std::set<std::string> watched_services_;
    std::set<std::string> dirty_services_;
    std::chrono::milliseconds stale_ttl_;
    bool stopping_;
    std::thread refresh_thread_;
};

std::string EncodeServiceInstance(const ServiceInstance &instance);
bool DecodeServiceInstance(const std::string &service,
                           const std::string &id,
                           const std::string &encoded,
                           ServiceInstance *instance);

} // namespace mprpc

#endif // ZOOKEEPERUTIL_H
