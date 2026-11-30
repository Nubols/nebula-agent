#pragma once
#include "runtime/execution/process_state.hpp"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <utility>

// Runtime ordering for queued hook work, transient aliases and deletion.
// These primitives own no routing, HTTP or terminal presentation.
struct HookOrderState {
    std::mutex mtx;
    std::condition_variable cv;
    unsigned long long next_ticket = 0;
    unsigned long long next_turn = 0;
    unsigned long long next_completion = 0;
    std::atomic<bool> retired{false};
    // A steered ticket runs before the next one in order; tickets that ran
    // early are skipped when the order reaches them.
    bool has_priority = false;
    unsigned long long priority = 0;
    std::set<unsigned long long> ran_early;
};

// Lets `ticket` run as soon as the current turn ends (steering).
void prioritize_hook_turn(const std::shared_ptr<HookOrderState>& state, unsigned long long ticket);

struct HookTicket {
    std::string chat_name;
    std::shared_ptr<HookOrderState> state;
    unsigned long long ticket = 0;
};

HookTicket reserve_hook_ticket(const std::string& chat);
std::string resolve_hook_alias(const std::string& chat);
void alias_hook_chat(const std::string& from, const std::string& to, const std::shared_ptr<HookOrderState>& state);
// Retarget existing queued work; weak aliases expire when that work finishes.
void rename_hook_chat(const std::string& from, const std::string& to);
void retire_hook_chat(const std::string& chat);
size_t hook_order_registry_size();

class HookTurnGate {
public:
    explicit HookTurnGate(HookTicket ticket)
        : state_(std::move(ticket.state))
        , ticket_(ticket.ticket) {
        std::unique_lock<std::mutex> lock(state_->mtx);
        while (!g_stop.load() && !state_->retired.load() &&
               (state_->has_priority ? state_->priority != ticket_ : state_->next_turn != ticket_))
            state_->cv.wait_for(lock, std::chrono::milliseconds(20));
    }

    ~HookTurnGate() {
        release();
    }

    void release() {
        if (released_)
            return;
        std::lock_guard<std::mutex> lock(state_->mtx);
        if (state_->has_priority && state_->priority == ticket_) {
            state_->has_priority = false;
            if (ticket_ != state_->next_turn)
                state_->ran_early.insert(ticket_);
            else
                ++state_->next_turn;
        } else if (state_->next_turn == ticket_) {
            ++state_->next_turn;
        }
        while (state_->ran_early.erase(state_->next_turn))
            ++state_->next_turn;
        state_->cv.notify_all();
        released_ = true;
    }

private:
    std::shared_ptr<HookOrderState> state_;
    unsigned long long ticket_;
    bool released_ = false;
};

class HookCompletionGate {
public:
    explicit HookCompletionGate(HookTicket ticket)
        : state_(std::move(ticket.state))
        , ticket_(ticket.ticket) {
        std::unique_lock<std::mutex> lock(state_->mtx);
        while (!g_stop.load() && !state_->retired.load() && state_->next_completion != ticket_)
            state_->cv.wait_for(lock, std::chrono::milliseconds(20));
    }

    ~HookCompletionGate() {
        std::lock_guard<std::mutex> lock(state_->mtx);
        if (state_->next_completion == ticket_)
            ++state_->next_completion;
        state_->cv.notify_all();
    }

private:
    std::shared_ptr<HookOrderState> state_;
    unsigned long long ticket_;
};
