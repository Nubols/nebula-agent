#include "runtime/configuration/capabilities.hpp"
#include "runtime/paths.hpp"
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <vector>
#include <cstdlib>
namespace fs = std::filesystem;
static long rss_kib() {
    std::ifstream status("/proc/self/status"); std::string line;
    while (std::getline(status,line)) if (line.rfind("VmRSS:",0) == 0) return std::stol(line.substr(6));
    return -1;
}
int main() {
    char pattern[] = "/tmp/nubols-capability-profile-XXXXXX";
    const char* temporary = mkdtemp(pattern); if (!temporary) return 1;
    const fs::path root(temporary);
    setenv("HOME",temporary,1);
    nebula::runtime::configure_paths({root.string(),(root/"state").string()});
    fs::create_directories(root/"state/skills");
    for (int i = 0; i < 32; ++i) {
        std::ofstream(root/"state/skills"/("skill-"+std::to_string(i)+".md"))
            << "---\nname: skill-" << i << "\ndescription: Profiling fixture\n---\n" << std::string(4096,'x');
    }
    const auto baseline = rss_kib();
    auto initial = nebula::runtime::capabilities(root.string());
    const auto warm = rss_kib();
    std::vector<double> times;
    for (int i = 0; i < 1000; ++i) {
        const auto start = std::chrono::steady_clock::now();
        const auto snapshot = nebula::runtime::capabilities(root.string());
        times.push_back(std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-start).count());
        if (snapshot != initial) return 2;
    }
    std::sort(times.begin(),times.end());
    std::cout << "32 definitions x 4 KiB; 1000 unchanged catalog accesses\n"
              << "Median " << times[500] << " us; p95 " << times[950] << " us\n"
              << "RSS KiB: before " << baseline << "; warm " << warm << "; after " << rss_kib() << "\n";
    fs::remove_all(root);
}
