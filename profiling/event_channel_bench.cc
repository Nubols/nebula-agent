// Optional Linux/glibc allocation attribution fixture. No agent dependency.
#ifdef BASELINE_CHANNEL
#include "baseline.hpp"
using Channel = SSEPipe;
#else
#include "runtime/execution/event_channel.hpp"
using Channel = EventChannel;
#endif
#include <malloc.h>
#include <unistd.h>
#include <fstream>
#include <iostream>
#include <vector>
#include <chrono>

static void sample(const char* phase) {
    const auto heap = mallinfo2();
    long rss = 0, total = 0;
    std::ifstream("/proc/self/statm") >> total >> rss;
    std::cout << phase << " live_heap=" << heap.uordblks
              << " free_heap=" << heap.fordblks
              << " rss=" << rss * sysconf(_SC_PAGESIZE) << "\n";
}
int main() {
    std::vector<std::shared_ptr<Channel>> channels;
    std::vector<std::shared_ptr<Channel::Reader>> readers;
    for (int i=0; i<25; ++i) {
        auto channel = std::make_shared<Channel>();
        readers.push_back(channel->subscribe());
        channels.push_back(std::move(channel));
    }
    sample("empty");
    const json event = {{"type","text"},{"content",std::string(1024,'x')}};
    const auto start = std::chrono::steady_clock::now();
    for (auto& channel : channels)
        for (int i=0; i<512; ++i) {
#ifdef BASELINE_CHANNEL
            channel->push(sse(event));
#else
            channel->push(event);
#endif
        }
    sample("active");
    for (auto& channel : channels) channel->complete_turn();
    sample("completed_pinned");
    for (int c=0; c<25; ++c)
        for (int i=0; i<512; ++i) channels[c]->pop(*readers[c]);
    readers.clear();
    sample("completed_drained");
    size_t retained = 0;
    for (auto& channel : channels) retained += channel->retained_bytes();
    std::cout << "retained_payload_bytes=" << retained << "\n";
    malloc_trim(0);
    sample("drained_trimmed");
    channels.clear();
    malloc_trim(0);
    sample("released");
    std::cout << "seconds=" << std::chrono::duration<double>(
        std::chrono::steady_clock::now()-start).count() << "\n";
}
