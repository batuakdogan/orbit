#pragma once
#include "runtime.hpp"
#include <string_view>

namespace orbit::native {
enum class Scenario : std::uint8_t { crash, outage, restart, stale, duplicate, exhaustion };
enum class Fault : std::uint8_t {
    scenario,
    input,
    ready,
    output,
    pending,
    outage,
    source,
    hung,
    temporary,
    stale_first,
    lost_ack,
    restart_failure
};

struct Policy {
    unsigned attempts = 3, restarts = 2, multiplier = 2;
    unsigned backoff_ms = 100, max_backoff_ms = 1000, restart_ms = 100;
    unsigned heartbeat_ms = 250, suspect_ms = 1500, timeout_ms = 3000;
    unsigned startup_ms = 5000, shutdown_ms = 1000, deadline_ms = 30000;
};
struct Plan {
    Scenario scenario;
    Config transfer;
    Policy policy{};
    Fault fault = Fault::scenario;
};
Plan recovery_defaults(Scenario scenario);
std::string_view scenario_name(Scenario scenario);
void validate(const Plan& plan);
unsigned delay_ms(const Policy& policy, unsigned failed_attempt);
std::uint8_t next_id(std::uint8_t id);

enum class State : std::uint8_t {
    submitted,
    assigned,
    input,
    ready,
    computing,
    pending,
    output,
    recovering,
    retrying,
    delivered,
    failed,
    cancelled
};
std::string_view state_name(State state);
struct Owner {
    Id worker;
    std::uint8_t incarnation, attempt;
    unsigned task = 1;
    bool operator==(const Owner&) const = default;
};
enum class Verdict : std::uint8_t { accepted, duplicate, stale, invalid };
struct Task {
    explicit Task(const Policy& limits, Deadline until) : policy(limits), deadline(until) {}
    Policy policy;
    Deadline deadline;
    Owner owner{Id::a, 0, 0};
    State state = State::submitted;
    bool input_available = false;
    Deadline assigned{};
    std::array<std::uint8_t, 3> last_incarnation{};
    const volatile std::sig_atomic_t* cancel{};
    std::size_t received{}, delivered{};
    std::string reason{};
    [[nodiscard]] bool terminal() const;
    void assign(Id worker, std::uint8_t incarnation, Deadline now);
    void transition(State to);
    void invalidate(std::string_view cause);
    [[nodiscard]] std::string_view retry_blocker(Deadline now) const;
    Verdict submit(Owner sender, View original, View bytes, std::optional<Deadline> now = {});
};
enum class Health : std::uint8_t { healthy, suspected, expired };
Health health(const Policy& policy, Clock::duration silence);

nlohmann::json recover(const Plan& plan, const std::string& executable, const Journal& journal = {},
                       const volatile std::sig_atomic_t* cancel = nullptr);
} // namespace orbit::native
