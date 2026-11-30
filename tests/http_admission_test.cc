#include "http/admission.hpp"
#include <atomic>
#include <cstdlib>
#include <future>
#include <iostream>
#include <thread>
#include <vector>
#ifdef __linux__
#    include <sched.h>
#endif

static void require(bool value, const char* message) {
    if (!value) {
        std::cerr << "FAIL: " << message << "\n";
        std::exit(1);
    }
}

int main() {
#ifdef __linux__
    // A burst can be queued before the idle workers get scheduled. The pool
    // must account for queued work when growing, rather than strand it behind
    // long-running jobs until another request arrives.
    cpu_set_t original, single;
    require(sched_getaffinity(0, sizeof(original), &original) == 0, "read CPU affinity");
    CPU_ZERO(&single);
    for (int cpu = 0; cpu < CPU_SETSIZE; ++cpu) {
        if (CPU_ISSET(cpu, &original)) {
            CPU_SET(cpu, &single);
            break;
        }
    }
    require(sched_setaffinity(0, sizeof(single), &single) == 0, "pin burst test");
    {
        httplib::ThreadPool pool(2, 4);
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        std::atomic<int> started{0};
        std::atomic<bool> finish{false};
        for (int i = 0; i < 4; ++i)
            require(pool.enqueue([&] {
                ++started;
                while (!finish)
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }),
                    "enqueue burst");
        auto until = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        while (started < 4 && std::chrono::steady_clock::now() < until)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        const bool all_started = started == 4;
        finish = true;
        pool.shutdown();
        require(all_started, "burst grows to existing worker limit without further requests");
    }
    require(sched_setaffinity(0, sizeof(original), &original) == 0, "restore CPU affinity");
#endif
    httplib::Server server;
    nebula::http::install_admission(server, 2, 2, 2, 4);
    server.set_keep_alive_max_count(1);
    std::atomic<int> entered{0}, effects{0};
    std::atomic<bool> release{false};
    server.Get("/hold", [&](const auto&, auto& response) {
        ++entered;
        while (!release)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        response.set_content("done", "text/plain");
    });
    server.Post("/work", [&](const auto&, auto& response) {
        ++effects;
        response.set_content("accepted", "text/plain");
    });
    int port = server.bind_to_any_port("127.0.0.1");
    require(port > 0, "bind ephemeral server");
    std::thread listener([&] {
        server.listen_after_bind();
    });
    std::vector<std::future<void>> holders;
    for (int i = 0; i < 2; ++i)
        holders.push_back(std::async(std::launch::async, [&] {
            httplib::Client client("127.0.0.1", port);
            auto result = client.Get("/hold");
            require(result && result->status == 200, "accepted work finishes normally");
        }));
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (entered != 2 && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    require(entered == 2, "normal pool saturates deterministically");
    std::vector<std::future<void>> overflow;
    for (int i = 0; i < 100; ++i)
        overflow.push_back(std::async(std::launch::async, [&] {
            httplib::Client client("127.0.0.1", port);
            client.set_read_timeout(15);
            auto result = client.Post("/work", std::string(65536, 'x'), "text/plain");
            require(result && result->status == 503, "overflow returns HTTP 503 rather than resetting");
            require(result->get_header_value("Retry-After") == "1", "overflow provides retry guidance");
        }));
    for (auto& future : overflow)
        future.get();
    require(effects == 0, "rejected requests do not invoke agent/tool route logic");
    release = true;
    for (auto& future : holders)
        future.get();
    httplib::Client client("127.0.0.1", port);
    auto recovered = client.Post("/work", "small", "text/plain");
    require(recovered && recovered->status == 200 && effects == 1, "normal admission recovers after saturation");
    server.stop();
    listener.join();
    // Saturating the streaming quota must leave a worker for stop/approval APIs.
    httplib::Server controls;
    nebula::http::install_admission(controls, 4, 4);
    controls.set_keep_alive_max_count(1);
    auto slots = std::make_shared<nebula::http::StreamSlots>(2);
    entered = 0;
    release = false;
    controls.Get("/stream", [&](const auto&, auto& response) {
        auto slot = slots->acquire(response);
        if (!slot)
            return;
        ++entered;
        while (!release)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        response.set_content("done", "text/plain");
    });
    controls.Post("/stop", [&](const auto&, auto& response) {
        release = true;
        response.set_content("stopped", "text/plain");
    });
    port = controls.bind_to_any_port("127.0.0.1");
    std::thread control_listener([&] {
        controls.listen_after_bind();
    });
    holders.clear();
    for (int i = 0; i < 2; ++i)
        holders.push_back(std::async(std::launch::async, [&] {
            httplib::Client connection("127.0.0.1", port);
            auto result = connection.Get("/stream");
            require(result && result->status == 200, "streams finish after control request");
        }));
    const auto control_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (entered != 2 && std::chrono::steady_clock::now() < control_deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    require(entered == 2, "streaming capacity saturated");
    httplib::Client control("127.0.0.1", port);
    control.set_read_timeout(5);
    auto excess = control.Get("/stream");
    require(excess && excess->status == 503, "stream quota rejects before starting a turn");
    auto stopped = control.Post("/stop", "", "text/plain");
    require(stopped && stopped->status == 200, "control request remains responsive with pinned streams");
    for (auto& future : holders)
        future.get();
    controls.stop();
    control_listener.join();
    std::cout << "PASS: bounded admission, 100 explicit overload responses and recovery\n";
}
