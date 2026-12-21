#include "orbit/sim/engine.hpp"

#include <limits>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace orbit::sim {

struct Engine::Event {
    const Engine& owner;
    Time when;
    Phase phase;
    std::uint64_t sequence;
    std::string kind;
    Action action;
};

Engine::Handle::Handle(const std::shared_ptr<Event>& event) : event_{event}, id_{event->sequence} {}

bool Engine::Later::operator()(const Entry& left, const Entry& right) const noexcept {
    return std::tie(left->when, left->phase, left->sequence) >
           std::tie(right->when, right->phase, right->sequence);
}

Engine::Handle Engine::schedule_at(Time when, Phase phase, std::string kind, Action action) {
    if (when < now_ || (when == now_ && phase < phase_)) {
        throw std::invalid_argument("event precedes the current simulation time or phase");
    }
    if (phase > Phase::observation || !action) {
        throw std::invalid_argument("event requires a valid phase and action");
    }
    constexpr std::string_view alphabet =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_.-";
    if (kind.empty() || kind.find_first_not_of(alphabet) != std::string::npos) {
        throw std::invalid_argument("event kind must match [A-Za-z0-9_.-]+");
    }
    if (sequence_ == std::numeric_limits<std::uint64_t>::max()) {
        throw std::overflow_error("event identifiers exhausted");
    }

    auto event = std::make_shared<Event>(
        Event{*this, when, phase, sequence_ + 1, std::move(kind), std::move(action)});
    queue_.push(event);
    ++sequence_;
    ++pending_;
    return Handle{event};
}

bool Engine::cancel(const Handle& handle) {
    const auto event = handle.event_.lock();
    if (!event || &event->owner != this || !event->action) {
        return false;
    }
    --pending_;
    ++cancelled_;
    // Capture destructors can trigger other cancellations. Record this one first.
    auto retired = std::exchange(event->action, {});
    record(*event, "cancelled");
    return true;
}

bool Engine::step() {
    return run(1).executed == 1;
}

RunResult Engine::run(std::optional<std::uint64_t> budget) {
    return execute(std::nullopt, budget);
}

RunResult Engine::run_until(Time horizon, std::optional<std::uint64_t> budget) {
    return execute(horizon, budget);
}

void Engine::request_pause() {
    if (!executing_) {
        throw std::logic_error("pause must be requested from a running handler");
    }
    pause_requested_ = true;
}

RunResult Engine::execute(std::optional<Time> horizon, std::optional<std::uint64_t> budget) {
    if (executing_) {
        throw std::logic_error("recursive simulation execution");
    }
    if (horizon && *horizon < now_) {
        throw std::invalid_argument("horizon precedes the current simulation time");
    }

    struct ResetOnExit {
        bool& flag;
        ~ResetOnExit() {
            flag = false;
        }
    };
    executing_ = true;
    const ResetOnExit reset{executing_};
    pause_requested_ = false;
    std::uint64_t executed = 0;
    while (true) {
        while (!queue_.empty() && !queue_.top()->action) {
            queue_.pop();
        }
        if (queue_.empty()) {
            return {StopReason::empty, executed};
        }
        if (horizon && queue_.top()->when > *horizon) {
            return {StopReason::horizon, executed};
        }
        if (budget && executed == *budget) {
            return {StopReason::budget, executed};
        }

        dispatch();
        ++executed;
        if (pause_requested_) {
            return {StopReason::paused, executed};
        }
    }
}

void Engine::dispatch() {
    // Detach the current generation before calling user code that can change the heap.
    const auto event = queue_.top();
    queue_.pop();
    --pending_;
    now_ = event->when;
    phase_ = event->phase;
    auto action = std::exchange(event->action, {});

    try {
        action(*this);
    } catch (...) {
        record(*event, "failed");
        throw;
    }
    record(*event, "executed");
}

void Engine::record(const Event& event, std::string_view outcome) noexcept {
    if (!journal_ || journal_failed_) {
        return;
    }

    try {
        // Build one fixed-schema line independently of the destination's locale and flags.
        std::ostringstream line;
        line.exceptions(std::ios::badbit | std::ios::failbit);
        line.imbue(std::locale::classic());
        line << R"({"v":1,"at_us":)" << now_.us() << R"(,"event_us":)" << event.when.us()
             << R"(,"phase":)" << static_cast<unsigned>(event.phase) << R"(,"id":)"
             << event.sequence << R"(,"seq":)" << event.sequence << R"(,"kind":")" << event.kind
             << R"(","outcome":")" << outcome << "\"}\n";
        const auto bytes = line.str();
        journal_->write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        journal_failed_ = !*journal_;
    } catch (...) {
        // A sink failure must not replace a handler exception or alter queue progress.
        journal_failed_ = true;
    }
}

} // namespace orbit::sim
