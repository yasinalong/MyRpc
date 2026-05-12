#include <event2/bufferevent.h>
#include <event2/buffer.h>
#include <event2/event.h>
#include <event2/listener.h>
#include <event2/thread.h>

#include <arpa/inet.h>

#include <signal.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>

namespace {

constexpr std::size_t kThreadCount = 8;
constexpr uint16_t kDefaultPort = 8888;

struct Worker {
    event_base *base = nullptr;
    evconnlistener *listener = nullptr;
    std::thread thread;
    std::size_t index = 0;
};

class EchoServer {
public:
    EchoServer(std::string host, uint16_t port)
        : host_(std::move(host)), port_(port)
    {
    }

    ~EchoServer()
    {
        shutdown();
    }

    void run()
    {
        initialize_thread_support();
        create_workers();
        install_signal_handlers();
        event_base_dispatch(workers_[0].base);
        shutdown();
    }

private:
    static void read_cb(bufferevent *bev, void *)
    {
        evbuffer *input = bufferevent_get_input(bev);
        evbuffer *output = bufferevent_get_output(bev);
        evbuffer_add_buffer(output, input);
    }

    static void event_cb(bufferevent *bev, short events, void *)
    {
        if (events & (BEV_EVENT_ERROR | BEV_EVENT_EOF)) {
            bufferevent_free(bev);
        }
    }

    static void accept_cb(evconnlistener *, evutil_socket_t fd, sockaddr *, int, void *ctx)
    {
        auto *worker = static_cast<Worker *>(ctx);
        evutil_make_socket_nonblocking(fd);

        bufferevent *bev = bufferevent_socket_new(worker->base, fd, BEV_OPT_CLOSE_ON_FREE);
        if (bev == nullptr) {
            std::cerr << "failed to create bufferevent for worker " << worker->index << std::endl;
            evutil_closesocket(fd);
            return;
        }

        bufferevent_setcb(bev, read_cb, nullptr, event_cb, nullptr);
        bufferevent_enable(bev, EV_READ | EV_WRITE);
    }

    static void signal_cb(evutil_socket_t, short, void *ctx)
    {
        auto *server = static_cast<EchoServer *>(ctx);
        server->request_stop();
    }

    void initialize_thread_support()
    {
        if (thread_support_initialized_) {
            return;
        }

        if (evthread_use_pthreads() != 0) {
            throw std::runtime_error("evthread_use_pthreads failed");
        }

        thread_support_initialized_ = true;
    }

    void create_workers()
    {
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(port_);

        if (inet_pton(AF_INET, host_.c_str(), &addr.sin_addr) != 1) {
            throw std::runtime_error("invalid listen address: " + host_);
        }

        for (std::size_t i = 0; i < workers_.size(); ++i) {
            workers_[i].index = i;
            workers_[i].base = event_base_new();
            if (workers_[i].base == nullptr) {
                throw std::runtime_error("event_base_new failed");
            }

            workers_[i].listener = evconnlistener_new_bind(
                workers_[i].base,
                accept_cb,
                &workers_[i],
                LEV_OPT_CLOSE_ON_FREE | LEV_OPT_REUSEABLE | LEV_OPT_REUSEABLE_PORT,
                -1,
                reinterpret_cast<sockaddr *>(&addr),
                sizeof(addr));

            if (workers_[i].listener == nullptr) {
                throw std::runtime_error("evconnlistener_new_bind failed");
            }
        }

        for (std::size_t i = 1; i < workers_.size(); ++i) {
            workers_[i].thread = std::thread([this, i]() {
                event_base_dispatch(workers_[i].base);
            });
        }
    }

    void install_signal_handlers()
    {
        signal_events_[0] = evsignal_new(workers_[0].base, SIGINT, signal_cb, this);
        signal_events_[1] = evsignal_new(workers_[0].base, SIGTERM, signal_cb, this);

        if (signal_events_[0] == nullptr || signal_events_[1] == nullptr) {
            throw std::runtime_error("evsignal_new failed");
        }

        if (evsignal_add(signal_events_[0], nullptr) != 0 || evsignal_add(signal_events_[1], nullptr) != 0) {
            throw std::runtime_error("evsignal_add failed");
        }
    }

    void request_stop()
    {
        bool expected = false;
        if (!stop_requested_.compare_exchange_strong(expected, true)) {
            return;
        }

        for (auto &worker : workers_) {
            if (worker.base != nullptr) {
                event_base_loopbreak(worker.base);
            }
        }
    }

    void shutdown()
    {
        request_stop();

        for (std::size_t i = 1; i < workers_.size(); ++i) {
            if (workers_[i].thread.joinable()) {
                workers_[i].thread.join();
            }
        }

        for (auto &signal_event : signal_events_) {
            if (signal_event != nullptr) {
                event_free(signal_event);
                signal_event = nullptr;
            }
        }

        for (auto &worker : workers_) {
            if (worker.listener != nullptr) {
                evconnlistener_free(worker.listener);
                worker.listener = nullptr;
            }

            if (worker.base != nullptr) {
                event_base_free(worker.base);
                worker.base = nullptr;
            }
        }
    }

    std::string host_;
    uint16_t port_;
    std::array<Worker, kThreadCount> workers_{};
    std::array<event *, 2> signal_events_{{nullptr, nullptr}};
    std::atomic<bool> stop_requested_{false};
    bool thread_support_initialized_ = false;
};

uint16_t parse_port(const char *text)
{
    if (text == nullptr || *text == '\0') {
        return kDefaultPort;
    }

    char *end = nullptr;
    long value = std::strtol(text, &end, 10);
    if (end == text || *end != '\0' || value <= 0 || value > 65535) {
        throw std::runtime_error(std::string("invalid port: ") + text);
    }

    return static_cast<uint16_t>(value);
}

} // namespace

int main(int argc, char *argv[])
{
    try {
        std::string host = "0.0.0.0";
        uint16_t port = kDefaultPort;

        if (argc >= 2) {
            host = argv[1];
        }

        if (argc >= 3) {
            port = parse_port(argv[2]);
        }

        EchoServer server(host, port);
        std::cout << "libevent echo server listening on " << host << ':' << port
                  << " with " << kThreadCount << " threads" << std::endl;
        server.run();
        return 0;
    } catch (const std::exception &ex) {
        std::cerr << "fatal: " << ex.what() << std::endl;
        return 1;
    }
}
//g++ -O2 -std=c++11 testlibevent.cc $(pkg-config --cflags --libs libevent_pthreads) -o testlibevent