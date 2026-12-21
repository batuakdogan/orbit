#pragma once

#include "orbit/sim/time.hpp"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <iosfwd>
#include <memory>
#include <optional>
#include <queue>
#include <string>
#include <string_view>

namespace orbit::sim {

// Numeric values define dispatch priority and are part of the journal format.
enum class Phase : std::uint8_t {
    completion = 0,
    disruption = 1,
    recovery = 2,
    submission = 3,
    deadline = 4,
    scheduling = 5,
    observation = 6,
};

enum class StopReason : std::uint8_t { empty, horizon, paused, budget };

struct RunResult {
    StopReason reason;
    std::uint64_t executed;
};

class Engine {
    struct Event;

  public:
    using Action = std::function<void(Engine&)>;

    class Handle {
      public:
        Handle() = default;
        [[nodiscard]] std::uint64_t id() const noexcept {
            return id_;
        }

      private:
        friend class Engine;
        explicit Handle(const std::shared_ptr<Event>& event);
        std::weak_ptr<Event> event_;
        std::uint64_t id_{};
    };

    Engine() = default;
    // The caller owns the stream and must keep it alive through the last transition.
    explicit Engine(std::ostream& journal) : journal_{&journal} {}
    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;
    Engine(Engine&&) = delete;
    Engine& operator=(Engine&&) = delete;
    ~Engine() = default;

    [[nodiscard]] Time now() const noexcept {
        return now_;
    }
    [[nodiscard]] std::size_t pending() const noexcept {
        return pending_;
    }
    [[nodiscard]] std::uint64_t cancelled() const noexcept {
        return cancelled_;
    }
    [[nodiscard]] bool journal_failed() const noexcept {
        return journal_failed_;
    }

    Handle schedule_at(Time when, Phase phase, std::string kind, Action action);
    bool cancel(const Handle& handle);

    bool step();
    RunResult run(std::optional<std::uint64_t> budget = std::nullopt);
    RunResult run_until(Time horizon, std::optional<std::uint64_t> budget = std::nullopt);
    void request_pause();

  private:
    using Entry = std::shared_ptr<Event>;
    struct Later {
        bool operator()(const Entry& left, const Entry& right) const noexcept;
    };

    RunResult execute(std::optional<Time> horizon, std::optional<std::uint64_t> budget);
    void dispatch();
    void record(const Event& event, std::string_view outcome) noexcept;

    std::priority_queue<Entry, std::deque<Entry>, Later> queue_;
    Time now_;
    Phase phase_{Phase::completion};
    std::uint64_t sequence_{};
    std::size_t pending_{};
    std::uint64_t cancelled_{};
    bool executing_{};
    bool pause_requested_{};
    std::ostream* journal_{};
    bool journal_failed_{};
};

} // namespace orbit::sim
