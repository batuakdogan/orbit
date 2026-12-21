#include "recovery.hpp"
#include <algorithm>
#include <limits>

namespace orbit::native {
std::string_view scenario_name(Scenario scenario) {
    constexpr std::array names{"crash-recovery", "planned-outage",   "worker-restart",
                               "stale-result",   "duplicate-result", "retry-exhaustion"};
    return names.at(static_cast<std::size_t>(scenario));
}
Plan recovery_defaults(Scenario scenario) {
    Plan plan{scenario, defaults(Demo::offload)};
    if (scenario == Scenario::outage)
        plan.transfer.input = {1'048'576, 0, Gap{400'000, 1'200'000}};
    return plan;
}
void validate(const Plan& plan) {
    validate(plan.transfer);
    const auto& p = plan.policy;
    if (!p.attempts || p.attempts > 8 || p.restarts > 8 || !p.multiplier || p.multiplier > 16 ||
        !p.backoff_ms || p.backoff_ms > p.max_backoff_ms || p.max_backoff_ms > 10000 ||
        !p.restart_ms || p.restart_ms > 10000)
        throw std::invalid_argument("require 1..8 attempts, 0..8 restarts, multiplier 1..16 and "
                                    "positive delays up to 10000 ms");
    if (p.heartbeat_ms < 10 || p.heartbeat_ms >= p.suspect_ms || p.suspect_ms >= p.timeout_ms ||
        p.timeout_ms > 30000 || !p.startup_ms || p.startup_ms > 10000 || !p.shutdown_ms ||
        p.shutdown_ms > 3000 || !p.deadline_ms || p.deadline_ms > 60000)
        throw std::invalid_argument("require 10 <= heartbeat < suspicion < timeout <= 30000 ms and "
                                    "bounded startup/shutdown/deadline");
}
unsigned delay_ms(const Policy& policy, unsigned failed_attempt) {
    if (!failed_attempt || failed_attempt > 8 || !policy.multiplier)
        throw std::invalid_argument("invalid backoff");
    unsigned delay = std::min(policy.backoff_ms, policy.max_backoff_ms);
    for (unsigned i = 1; i < failed_attempt; ++i) {
        if (delay > policy.max_backoff_ms / policy.multiplier)
            return policy.max_backoff_ms;
        delay *= policy.multiplier;
    }
    return delay;
}
std::uint8_t next_id(std::uint8_t id) {
    if (id == std::numeric_limits<std::uint8_t>::max())
        throw std::overflow_error("identity exhausted");
    return static_cast<std::uint8_t>(id + 1U);
}
Health health(const Policy& policy, Clock::duration silence) {
    using std::chrono::milliseconds;
    if (silence >= milliseconds(policy.timeout_ms))
        return Health::expired;
    return silence >= milliseconds(policy.suspect_ms) ? Health::suspected : Health::healthy;
}
std::string_view state_name(State state) {
    constexpr std::array names{"submitted",
                               "assigned",
                               "transferring_input",
                               "ready",
                               "computing",
                               "result_pending",
                               "transferring_result",
                               "recovery_pending",
                               "retrying",
                               "delivered",
                               "failed",
                               "cancelled"};
    return names.at(static_cast<std::size_t>(state));
}
bool Task::terminal() const {
    return state == State::delivered || state == State::failed || state == State::cancelled;
}
void Task::assign(Id worker, std::uint8_t incarnation, Deadline now) {
    if (now >= deadline)
        throw Timeout{};
    if ((state != State::submitted && state != State::retrying) || !incarnation ||
        (worker != Id::b && worker != Id::c) || !retry_blocker(now).empty() ||
        incarnation <= last_incarnation.at(static_cast<unsigned>(worker) - 1U))
        throw std::logic_error("ineligible assignment");
    owner = {worker, incarnation, next_id(owner.attempt)};
    last_incarnation.at(static_cast<unsigned>(worker) - 1U) = incarnation;
    assigned = now;
    received = delivered = 0;
    state = State::assigned;
}
void Task::transition(State to) {
    if (terminal())
        throw std::logic_error("terminal task");
    if (to == State::failed || to == State::cancelled ||
        (state == State::assigned && to == State::input) ||
        (state == State::input && to == State::ready && received == input_size) ||
        (state == State::ready && to == State::computing) ||
        (state == State::computing && to == State::pending) ||
        (state == State::pending && to == State::output) ||
        (state == State::recovering && to == State::retrying)) {
        state = to;
        return;
    }
    throw std::logic_error("illegal task transition");
}
void Task::invalidate(std::string_view cause) {
    if (state < State::assigned || state > State::output)
        throw std::logic_error("no live attempt");
    reason = cause;
    state = State::recovering;
}
std::string_view Task::retry_blocker(Deadline now) const {
    if (terminal())
        return "terminal";
    if (now >= deadline)
        return "deadline_exceeded";
    if (!input_available)
        return "source_unavailable";
    if (owner.attempt >= policy.attempts)
        return "retry_budget_exhausted";
    return {};
}
Verdict Task::submit(Owner sender, View original, View bytes, std::optional<Deadline> now) {
    if (sender != owner || (state != State::output && state != State::delivered))
        return Verdict::stale;
    if (delivered != output_size || !verify(original, bytes))
        return Verdict::invalid;
    if (state == State::delivered)
        return Verdict::duplicate;
    if (cancel && *cancel)
        throw Interrupted{};
    if (now.value_or(Clock::now()) >= deadline)
        throw Timeout{};
    state = State::delivered;
    return Verdict::accepted;
}
} // namespace orbit::native
