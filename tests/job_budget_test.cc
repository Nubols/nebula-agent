#include "runtime/execution/job_budget.hpp"
#include <cassert>
#include <iostream>
#include <vector>
using namespace std::chrono_literals;
int main() {
    std::atomic<bool> root{false}, child{false};
    {
        auto budget = std::make_shared<JobBudget>(10, 100, root);
        JobStopScope stop(budget, &child);
        std::atomic<int> admitted{0};
        std::vector<std::thread> threads;
        for (int i = 0; i < 12; ++i)
            threads.emplace_back([&] {
                for (int j = 0; j < 100; ++j)
                    if (budget->reserve_request())
                        ++admitted;
            });
        for (auto& thread : threads)
            thread.join();
        assert(admitted == 100 && root && child);
        assert(budget->reason() == "request_budget");
        assert(budget->summary()["requests"] == 100);
    }
    root = false;
    child = false;
    {
        auto budget = std::make_shared<JobBudget>(1, 1, root);
        JobStopScope stop(budget, &child);
        assert(budget->reserve_request());
        assert(!root && !child && budget->reason().empty());
        const auto until = std::chrono::steady_clock::now() + 2s;
        while (!child && std::chrono::steady_clock::now() < until)
            std::this_thread::sleep_for(10ms);
        assert(child && root && budget->reason() == "time_budget");
    }
    root = false;
    child = false;
    {
        auto budget = std::make_shared<JobBudget>(10, 1, root);
        {
            std::atomic<bool> temporary{false};
            JobStopScope outer(budget, &temporary);
            { JobStopScope inner(budget, &temporary); }
        }
        JobStopScope stop(budget, &child);
        root = true;
        const auto until = std::chrono::steady_clock::now() + 1s;
        while (!child && std::chrono::steady_clock::now() < until)
            std::this_thread::sleep_for(10ms);
        assert(child && budget->reason().empty());
        std::atomic<bool> late{false};
        JobStopScope late_stop(budget, &late);
        assert(late && !budget->reserve_request());
    }
    root = false;
    {
        auto budget = std::make_shared<JobBudget>(10, 3, root);
        for (const auto* status : {"subscription", "estimated_api_cost", "unknown_pricing"}) {
            assert(budget->reserve_request());
            budget->record({{"tokens", {{"measured", true}, {"input", 100}, {"output", 20}, {"cached", 40}, {"total", 120}}},
                            {"price_estimate", {{"status", status}, {"amount", 0.5}}}});
        }
        const auto usage = budget->summary();
        assert(usage["tokens"] == 360 && usage["input"] == 300 && usage["output"] == 60 && usage["cached"] == 120);
        assert(usage["estimated_api_cost"] == 0.5 && usage["priced_requests"] == 1 && usage["subscription_requests"] == 1 &&
               usage["unknown_pricing_requests"] == 1);
        assert(!root); // Reporting does not consume requests or charge subscription/unknown usage.
    }
    std::cout << "PASS: atomic whole-job cap, exact-cap completion, deadline, external cancellation and stop lifetimes\n";
}
