#include "zookeeperutil.h"

#include "Log/Logging.h"
#include "mprpcapplication.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <exception>
#include <sstream>
#include <unistd.h>

namespace {

std::string ZkError(int code)
{
    const char *message = zerror(code);
    return message == nullptr ? "unknown ZooKeeper error" : message;
}

std::string InstancePath(const mprpc::ServiceInstance &instance)
{
    return "/mprpc/services/" + instance.service + "/instances/" + instance.id;
}

} // namespace

ZkClient::ZkClient()
    : handle_(nullptr),
      connected_(false),
      starting_(false),
      session_generation_(0)
{
}

ZkClient::~ZkClient()
{
    zhandle_t *handle = nullptr;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        handle = handle_;
        handle_ = nullptr;
        connected_ = false;
    }
    if (handle != nullptr)
    {
        std::lock_guard<std::mutex> operation_lock(operation_mutex_);
        zookeeper_close(handle);
    }
}

bool ZkClient::Start(std::string *error)
{
    std::unique_lock<std::mutex> lock(mutex_);
    if (connected_ && handle_ != nullptr)
    {
        return true;
    }
    if (starting_)
    {
        const bool ready = connected_condition_.wait_for(
            lock, std::chrono::seconds(10), [this] { return connected_ || !starting_; });
        if (!ready || !connected_)
        {
            if (error != nullptr) *error = "ZooKeeper connection timed out";
            return false;
        }
        return true;
    }

    zhandle_t *old_handle = handle_;
    handle_ = nullptr;
    connected_ = false;
    starting_ = true;
    lock.unlock();
    if (old_handle != nullptr)
    {
        std::lock_guard<std::mutex> operation_lock(operation_mutex_);
        zookeeper_close(old_handle);
    }

    const std::string host = MprpcApplication::GetInstance().GetConfig().Load("zookeeperip");
    const std::string port = MprpcApplication::GetInstance().GetConfig().Load("zookeeperport");
    if (host.empty() || port.empty())
    {
        lock.lock();
        starting_ = false;
        connected_condition_.notify_all();
        if (error != nullptr) *error = "zookeeperip or zookeeperport is not configured";
        return false;
    }

    zoo_set_debug_level(ZOO_LOG_LEVEL_ERROR);
    const std::string connection = host + ":" + port;
    zhandle_t *new_handle = zookeeper_init(connection.c_str(),
                                           &ZkClient::SessionWatcher,
                                           30000,
                                           nullptr,
                                           this,
                                           0);
    lock.lock();
    handle_ = new_handle;
    if (new_handle == nullptr)
    {
        starting_ = false;
        connected_condition_.notify_all();
        if (error != nullptr) *error = "zookeeper_init failed";
        return false;
    }

    const bool ready = connected_condition_.wait_for(
        lock, std::chrono::seconds(10), [this] { return connected_ || !starting_; });
    if (!ready || !connected_)
    {
        starting_ = false;
        if (error != nullptr) *error = "ZooKeeper connection timed out";
        return false;
    }
    LOG_INFO << "ZooKeeper session connected";
    return true;
}

bool ZkClient::IsConnected() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return connected_ && handle_ != nullptr;
}

std::uint64_t ZkClient::SessionGeneration() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return session_generation_;
}

void ZkClient::SessionWatcher(zhandle_t *, int type, int state,
                              const char *, void *watcher_context)
{
    if (type == ZOO_SESSION_EVENT && watcher_context != nullptr)
    {
        static_cast<ZkClient *>(watcher_context)->HandleSessionEvent(state);
    }
}

void ZkClient::ChildrenWatcher(zhandle_t *, int type, int,
                               const char *path, void *watcher_context)
{
    if ((type == ZOO_CHILD_EVENT || type == ZOO_DELETED_EVENT || type == ZOO_CREATED_EVENT) &&
        watcher_context != nullptr && path != nullptr)
    {
        static_cast<ZkClient *>(watcher_context)->HandleChildrenEvent(path);
    }
}

void ZkClient::HandleSessionEvent(int state)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (state == ZOO_CONNECTED_STATE)
    {
        if (!connected_) ++session_generation_;
        connected_ = true;
        starting_ = false;
    }
    else
    {
        connected_ = false;
        if (state == ZOO_EXPIRED_SESSION_STATE ||
            state == ZOO_AUTH_FAILED_STATE)
        {
            starting_ = false;
            LOG_ERROR << "ZooKeeper session lost, state=" << state;
        }
        else
        {
            LOG_INFO << "ZooKeeper session is not connected, state="
                     << state;
        }
    }
    connected_condition_.notify_all();
}

void ZkClient::HandleChildrenEvent(const std::string &path)
{
    ChildrenChangedCallback callback;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto found = child_watchers_.find(path);
        if (found != child_watchers_.end()) callback = found->second;
    }
    if (callback) callback(path);
}

bool ZkClient::EnsureConnected(std::string *error)
{
    return IsConnected() || Start(error);
}

bool ZkClient::Create(const char *path, const char *data, int datalen,
                      int state, std::string *error)
{
    if (path == nullptr || !EnsureConnected(error)) return false;
    std::lock_guard<std::mutex> operation_lock(operation_mutex_);
    zhandle_t *handle = nullptr;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        handle = handle_;
    }
    if (handle == nullptr)
    {
        if (error != nullptr) *error = "ZooKeeper handle is unavailable";
        return false;
    }
    Stat existing_stat;
    const int exists = zoo_exists(handle, path, 0, &existing_stat);
    if (exists == ZOK)
    {
        if (state == ZOO_EPHEMERAL)
        {
            const clientid_t *client_id = zoo_client_id(handle);
            if (client_id == nullptr ||
                existing_stat.ephemeralOwner != client_id->client_id)
            {
                if (error != nullptr)
                    *error = "ephemeral node is owned by another ZooKeeper session";
                return false;
            }
            const int updated = zoo_set(
                handle, path, data, datalen, -1);
            if (updated != ZOK)
            {
                if (error != nullptr) *error = ZkError(updated);
                return false;
            }
        }
        return true;
    }
    if (exists != ZNONODE)
    {
        if (error != nullptr) *error = ZkError(exists);
        return false;
    }

    char created_path[512] = {0};
    const int result = zoo_create(handle,
                                  path,
                                  data,
                                  datalen,
                                  &ZOO_OPEN_ACL_UNSAFE,
                                  state,
                                  created_path,
                                  sizeof(created_path));
    if (result != ZOK && result != ZNODEEXISTS)
    {
        if (error != nullptr) *error = ZkError(result);
        LOG_ERROR << "create znode failed path=" << path << " error=" << ZkError(result);
        return false;
    }
    LOG_INFO << "created znode path=" << path;
    return true;
}

bool ZkClient::EnsurePath(const std::string &path, std::string *error)
{
    if (path.empty() || path[0] != '/')
    {
        if (error != nullptr) *error = "ZooKeeper path must be absolute";
        return false;
    }
    std::size_t position = 1;
    while (position <= path.size())
    {
        const std::size_t slash = path.find('/', position);
        const std::string current = path.substr(0, slash == std::string::npos ? path.size() : slash);
        if (!current.empty() && !Create(current.c_str(), nullptr, 0, 0, error)) return false;
        if (slash == std::string::npos) break;
        position = slash + 1;
    }
    return true;
}

bool ZkClient::Delete(const std::string &path)
{
    std::string error;
    if (!EnsureConnected(&error)) return false;
    std::lock_guard<std::mutex> operation_lock(operation_mutex_);
    zhandle_t *handle = nullptr;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        handle = handle_;
    }
    if (handle == nullptr) return false;
    const int result = zoo_delete(handle, path.c_str(), -1);
    return result == ZOK || result == ZNONODE;
}

std::string ZkClient::GetData(const char *path, std::string *error)
{
    if (error != nullptr) error->clear();
    if (path == nullptr)
    {
        if (error != nullptr) *error = "ZooKeeper path is null";
        return std::string();
    }
    if (!EnsureConnected(error)) return std::string();
    std::lock_guard<std::mutex> operation_lock(operation_mutex_);
    zhandle_t *handle = nullptr;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        handle = handle_;
    }
    if (handle == nullptr)
    {
        if (error != nullptr) *error = "ZooKeeper handle is unavailable";
        return std::string();
    }
    Stat stat;
    const int exists = zoo_exists(handle, path, 0, &stat);
    if (exists != ZOK)
    {
        if (error != nullptr) *error = ZkError(exists);
        LOG_ERROR << "get znode failed path=" << path << " error=" << ZkError(exists);
        return std::string();
    }
    std::size_t capacity = static_cast<std::size_t>(std::max(1, stat.dataLength));
    for (int attempt = 0; attempt < 4; ++attempt)
    {
        std::vector<char> buffer(capacity);
        int length = static_cast<int>(buffer.size());
        const int result = zoo_get(handle, path, 0, buffer.data(), &length, &stat);
        if (result == ZOK)
            return std::string(buffer.data(), static_cast<std::size_t>(length));
        if (result != ZMARSHALLINGERROR)
        {
            if (error != nullptr) *error = ZkError(result);
            LOG_ERROR << "get znode failed path=" << path << " error=" << ZkError(result);
            return std::string();
        }
        const std::size_t reported = stat.dataLength > 0
            ? static_cast<std::size_t>(stat.dataLength) : capacity * 2;
        capacity = std::max(capacity * 2, reported);
    }
    if (error != nullptr) *error = "znode data changed too frequently while reading";
    return std::string();
}

std::vector<std::string> ZkClient::GetChildren(const std::string &path,
                                                bool watch,
                                                std::string *error)
{
    std::vector<std::string> children;
    if (!EnsureConnected(error)) return children;
    std::lock_guard<std::mutex> operation_lock(operation_mutex_);
    zhandle_t *handle = nullptr;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        handle = handle_;
    }
    if (handle == nullptr)
    {
        if (error != nullptr) *error = "ZooKeeper handle is unavailable";
        return children;
    }
    String_vector values;
    values.count = 0;
    values.data = nullptr;
    const int result = watch
        ? zoo_wget_children(handle, path.c_str(), &ZkClient::ChildrenWatcher, this, &values)
        : zoo_get_children(handle, path.c_str(), 0, &values);
    if (result != ZOK)
    {
        if (error != nullptr) *error = ZkError(result);
        return children;
    }
    children.reserve(static_cast<std::size_t>(values.count));
    for (int i = 0; i < values.count; ++i)
    {
        children.push_back(values.data[i]);
    }
    deallocate_String_vector(&values);
    return children;
}

void ZkClient::WatchChildren(const std::string &path,
                             const ChildrenChangedCallback &callback)
{
    std::lock_guard<std::mutex> lock(mutex_);
    child_watchers_[path] = callback;
}

namespace mprpc {

std::string EncodeServiceInstance(const ServiceInstance &instance)
{
    std::ostringstream encoded;
    encoded << "endpoint=" << instance.endpoint << '\n'
            << "version=" << instance.version << '\n'
            << "zone=" << instance.zone << '\n'
            << "weight=" << instance.weight << '\n';
    for (const auto &entry : instance.metadata)
    {
        encoded << "meta." << entry.first << '=' << entry.second << '\n';
    }
    return encoded.str();
}

bool DecodeServiceInstance(const std::string &service,
                           const std::string &id,
                           const std::string &encoded,
                           ServiceInstance *instance)
{
    if (instance == nullptr) return false;
    ServiceInstance parsed;
    parsed.id = id;
    parsed.service = service;
    std::istringstream input(encoded);
    std::string line;
    while (std::getline(input, line))
    {
        const std::size_t separator = line.find('=');
        if (separator == std::string::npos) continue;
        const std::string key = line.substr(0, separator);
        const std::string value = line.substr(separator + 1);
        if (key == "endpoint") parsed.endpoint = value;
        else if (key == "version") parsed.version = value;
        else if (key == "zone") parsed.zone = value;
        else if (key == "weight") parsed.weight = std::atoi(value.c_str());
        else if (key.compare(0, 5, "meta.") == 0) parsed.metadata[key.substr(5)] = value;
    }
    if (parsed.endpoint.empty())
    {
        // Accept the original single-value endpoint for a smoother migration.
        if (encoded.find('=') == std::string::npos) parsed.endpoint = encoded;
    }
    if (parsed.endpoint.empty()) return false;
    *instance = parsed;
    return true;
}

ZkRegistry::ZkRegistry()
    : client_(new ZkClient()),
      observed_generation_(0),
      stopping_(false),
      recovery_thread_(&ZkRegistry::RecoveryLoop, this)
{
}

ZkRegistry::~ZkRegistry()
{
    stopping_ = true;
    if (recovery_thread_.joinable()) recovery_thread_.join();
    std::map<std::string, ServiceInstance> registered;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        registered.swap(registered_);
    }
    for (const auto &entry : registered) client_->Delete(entry.first);
}

bool ZkRegistry::RegisterOnce(const ServiceInstance &instance, std::string *error)
{
    const std::string parent = "/mprpc/services/" + instance.service + "/instances";
    if (!client_->EnsurePath(parent, error)) return false;
    const std::string encoded = EncodeServiceInstance(instance);
    return client_->Create(InstancePath(instance).c_str(),
                           encoded.data(),
                           static_cast<int>(encoded.size()),
                           ZOO_EPHEMERAL,
                           error);
}

bool ZkRegistry::Register(const ServiceInstance &instance, std::string *error)
{
    if (instance.service.empty() || instance.id.empty() || instance.endpoint.empty())
    {
        if (error != nullptr) *error = "service, instance id and endpoint are required";
        return false;
    }
    if (!RegisterOnce(instance, error)) return false;
    std::lock_guard<std::mutex> lock(mutex_);
    registered_[InstancePath(instance)] = instance;
    observed_generation_ = client_->SessionGeneration();
    return true;
}

void ZkRegistry::Unregister(const ServiceInstance &instance)
{
    const std::string path = InstancePath(instance);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        registered_.erase(path);
    }
    client_->Delete(path);
}

void ZkRegistry::RecoveryLoop()
{
    while (!stopping_)
    {
        for (int i = 0; i < 10 && !stopping_; ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        if (stopping_) return;
        std::string error;
        if (!client_->IsConnected() && !client_->Start(&error))
        {
            LOG_ERROR << "ZooKeeper reconnect failed: " << error;
            continue;
        }
        const std::uint64_t generation = client_->SessionGeneration();
        std::vector<ServiceInstance> instances;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (generation == observed_generation_) continue;
            for (const auto &entry : registered_) instances.push_back(entry.second);
        }
        bool all_registered = true;
        for (const ServiceInstance &instance : instances)
        {
            if (!RegisterOnce(instance, &error))
            {
                all_registered = false;
                LOG_ERROR << "service re-registration failed: " << error;
            }
        }
        if (all_registered)
        {
            std::lock_guard<std::mutex> lock(mutex_);
            observed_generation_ = generation;
        }
    }
}

ZkServiceResolver::ZkServiceResolver(
    std::chrono::milliseconds stale_ttl)
    : client_(new ZkClient()),
      stale_ttl_(stale_ttl.count() < 0
                     ? std::chrono::milliseconds(0)
                     : stale_ttl),
      stopping_(false),
      refresh_thread_(&ZkServiceResolver::RefreshLoop, this)
{
}

ZkServiceResolver::~ZkServiceResolver()
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
    }
    condition_.notify_all();
    if (refresh_thread_.joinable()) refresh_thread_.join();
}

std::vector<ServiceInstance> ZkServiceResolver::Refresh(const std::string &service,
                                                         std::string *error)
{
    const std::string parent = "/mprpc/services/" + service + "/instances";
    std::string refresh_error;
    const std::vector<std::string> children =
        client_->GetChildren(parent, true, &refresh_error);
    std::vector<ServiceInstance> instances;
    if (refresh_error.empty())
    {
        for (const std::string &child : children)
        {
            ServiceInstance instance;
            std::string child_error;
            const std::string data = client_->GetData(
                (parent + "/" + child).c_str(), &child_error);
            if (!child_error.empty())
            {
                refresh_error = child_error;
                break;
            }
            if (DecodeServiceInstance(service, child, data, &instance))
                instances.push_back(instance);
        }
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (refresh_error.empty())
        {
            snapshots_[service] = instances;
            last_successful_refresh_[service] =
                std::chrono::steady_clock::now();
        }
        else
        {
            const auto previous = snapshots_.find(service);
            const auto refreshed = last_successful_refresh_.find(service);
            const bool fresh_enough =
                previous != snapshots_.end() &&
                refreshed != last_successful_refresh_.end() &&
                std::chrono::steady_clock::now() - refreshed->second <=
                    stale_ttl_;
            if (fresh_enough)
            {
                instances = previous->second;
            }
            else
            {
                instances.clear();
                snapshots_[service].clear();
            }
        }
    }
    if (error != nullptr) *error = refresh_error;
    return instances;
}

std::vector<ServiceInstance> ZkServiceResolver::Resolve(const std::string &service,
                                                         std::string *error)
{
    bool needs_refresh = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto found = snapshots_.find(service);
        if (found != snapshots_.end()) return found->second;
        needs_refresh = watched_services_.insert(service).second;
    }
    if (needs_refresh)
    {
        const std::string parent = "/mprpc/services/" + service + "/instances";
        client_->WatchChildren(parent, [this, service](const std::string &) {
            MarkDirty(service);
        });
    }
    return Refresh(service, error);
}

void ZkServiceResolver::Watch(const std::string &service,
                              const UpdateCallback &callback)
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        callbacks_[service].push_back(callback);
    }
    std::string ignored;
    const std::vector<ServiceInstance> instances = Resolve(service, &ignored);
    if (callback) callback(instances);
}

void ZkServiceResolver::MarkDirty(const std::string &service)
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        dirty_services_.insert(service);
    }
    condition_.notify_one();
}

void ZkServiceResolver::RefreshLoop()
{
    while (true)
    {
        std::set<std::string> services;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            condition_.wait_for(lock, std::chrono::seconds(30), [this] {
                return stopping_ || !dirty_services_.empty();
            });
            if (stopping_) return;
            services.swap(dirty_services_);
            if (services.empty()) services = watched_services_; // polling fallback
        }
        for (const std::string &service : services)
        {
            std::string error;
            const std::vector<ServiceInstance> instances = Refresh(service, &error);
            if (!error.empty())
            {
                LOG_ERROR << "resolver refresh failed service=" << service << " error=" << error;
            }
            std::vector<UpdateCallback> callbacks;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                callbacks = callbacks_[service];
            }
            for (const UpdateCallback &callback : callbacks)
            {
                if (!callback) continue;
                try
                {
                    callback(instances);
                }
                catch (const std::exception &exception)
                {
                    LOG_ERROR << "resolver callback failed service="
                              << service
                              << " error=" << exception.what();
                }
                catch (...)
                {
                    LOG_ERROR << "resolver callback failed service="
                              << service << " error=unknown";
                }
            }
        }
    }
}

} // namespace mprpc
