#pragma once

#include "orbit/sim/engine.hpp"

#include <cstdint>
#include <iosfwd>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace orbit::experiment {

using sim::Time;
using Timestamp = std::optional<Time>;

// Positive values are catalog IDs. Negative values preserve the synthetic v1 namespace.
enum class Satellite : std::int32_t { A = -2, B = -1, unassigned = 0, max_catalog = 339999 };

struct Link {
    Satellite first;
    std::optional<Satellite> second; // absent for a downlink to the plan's station
    auto operator<=>(const Link&) const = default;
    static const Link AB, AG, BG;
};

constexpr Link pair_link(Satellite a, Satellite b) {
    return a < b ? Link{a, b} : Link{b, a};
}
constexpr Link downlink(Satellite node) {
    return {node, std::nullopt};
}
inline constexpr Link Link::AB = pair_link(Satellite::A, Satellite::B);
inline constexpr Link Link::AG = downlink(Satellite::A);
inline constexpr Link Link::BG = downlink(Satellite::B);
enum class Policy : std::uint8_t { ecf, egd };
enum class State : std::uint8_t {
    pending,
    submitted,
    assigned,
    waiting_input,
    transferring_input,
    ready,
    computing,
    computed,
    waiting_downlink,
    downlinking,
    delivered,
    failed
};

std::string_view name(State state);
inline std::string name(Satellite node) {
    if (node == Satellite::A)
        return "A";
    if (node == Satellite::B)
        return "B";
    return std::to_string(static_cast<std::int32_t>(node));
}
constexpr std::string_view name(Policy policy) {
    return policy == Policy::ecf ? "ecf" : "egd";
}

struct Interval {
    Link link;
    Time start;
    Time end;
    bool operator==(const Interval&) const = default;
};

struct RangeSample {
    Time at;
    std::int64_t meters;
    bool operator==(const RangeSample&) const = default;
};

struct Contact {
    Interval window;
    std::int64_t bitrate_bps;
    std::int64_t distance_m;
    std::vector<RangeSample> samples{};
    bool operator==(const Contact&) const = default;
};

struct Slot {
    Time start;
    Time arrival;
    std::int64_t bitrate_bps;
};

std::int64_t serialized_bytes(const Slot& slot, Time stop, std::int64_t bytes);

class ContactIndex {
  public:
    explicit ContactIndex(const std::vector<Contact>& contacts);
    [[nodiscard]] std::optional<Interval> current_or_next(Link link, Time when) const;
    [[nodiscard]] std::optional<std::int64_t> range_m(Link link, Time when) const;
    [[nodiscard]] std::vector<Satellite> neighbors(Satellite node, Time when) const;
    [[nodiscard]] std::optional<Slot> next_slot(Link link, Time ready, std::int64_t bytes) const;

    void cap(Link link, std::int64_t rate);

  private:
    std::map<Link, std::int64_t> caps_;
    std::map<Link, std::vector<Contact>> links_;
    [[nodiscard]] const Contact* find(Link link, Time when) const;
};

// Only this part of the environment is published to the scheduler.
struct Plan {
    Time horizon;
    std::map<Satellite, std::int64_t> compute_rate_units_per_second;
    std::vector<Contact> contacts;
    std::string station{"G"};
    bool operator==(const Plan&) const = default;
};

// Synthetic v1 defaults preserve the original A-to-G workload.
struct Task {
    std::string id;
    Time submission;
    Time deadline;
    std::int64_t input_bytes;
    std::int64_t output_bytes;
    std::int64_t work_units;
    Satellite source{Satellite::A};
    std::string destination{"G"};
    std::string profile{};
    bool operator==(const Task&) const = default;
};

enum class FaultKind : std::uint8_t { satellite, cpu, link, bandwidth };
struct Fault {
    FaultKind kind{};
    Link target;
    Time start;
    Timestamp end;
    std::int64_t rate{};
    bool operator==(const Fault&) const = default;
};

struct Scenario {
    std::string name;
    Plan plan;
    std::vector<Task> tasks;
    std::vector<Interval> outages;
    std::vector<Fault> faults{};
};

struct Decision {
    Satellite executor;
    Time input_ready;
    Time compute_finish;
    Timestamp delivery;
};

struct Projection {
    Satellite node;
    Time cpu;
    Timestamp input, start, finish, ground, delivery;
    std::string reason;
};
struct Placement {
    Time at;
    Satellite executor;
    std::vector<Projection> candidates;
};
struct Milestone {
    Time at;
    std::string action;
    Satellite executor;
    unsigned attempt;
    unsigned fault;
};
struct Audit {
    std::vector<Placement> decisions;
    std::vector<Milestone> history;
};

struct Result {
    std::string id;
    State state{State::pending};
    Decision decision{};
    Timestamp input_ready;
    Timestamp compute_start;
    Timestamp compute_finish;
    Timestamp delivery;
    std::optional<sim::Duration> latency;
    std::optional<bool> deadline_met;
    std::int64_t inter_satellite_bytes{};
    std::int64_t downlink_bytes{};
    std::int64_t wasted_bytes{};
    unsigned computations{};
    unsigned interruptions{};
    unsigned retries{};
    unsigned successful_retries{};
    unsigned accepted_results{};
    unsigned assignments{};
    std::int64_t retransmitted_bytes{};
    std::map<Satellite, std::int64_t> cancelled_cpu_us{};
};

struct ActiveTransfer {
    std::string task;
    Satellite from;
    std::optional<Satellite> to;
    Slot slot;
};
enum class Observation : std::uint8_t { last_event, cursor };
struct Inspection {
    Time now;
    std::uint64_t events{};
    std::vector<Result> tasks;
    std::map<Satellite, std::vector<std::string>> processors;
    std::vector<Interval> visible;
    std::vector<Link> disrupted;
    std::vector<unsigned> active_faults;
    std::vector<ActiveTransfer> transfers;
};

// Owns its inputs and callback state. An optional journal is borrowed for the session.
class Session {
  public:
    Session(Scenario scenario, Policy policy, std::ostream* journal = nullptr,
            bool observe = false);
    [[nodiscard]] const Audit& audit(std::size_t index) const;
    ~Session();
    [[nodiscard]] Time now() const;
    [[nodiscard]] bool finished() const;
    // Furthest observed tick, including idle time after a completed inclusive advance.
    [[nodiscard]] Time cursor() const;
    [[nodiscard]] std::uint64_t events() const;
    [[nodiscard]] Inspection inspect(Observation at = Observation::last_event) const;
    [[nodiscard]] const Scenario& scenario() const;
    [[nodiscard]] Policy policy() const;
    sim::RunResult advance(Time until, std::optional<std::uint64_t> budget = std::nullopt);
    sim::RunResult process(std::uint64_t budget);
    void finish();

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

Scenario read_scenario(std::istream& source);
std::vector<Result> simulate(const Scenario& scenario, Policy policy,
                             std::ostream* journal = nullptr);

} // namespace orbit::experiment
