#pragma once

#include "orbit/sim/time.hpp"

#include <cstdint>
#include <iosfwd>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace orbit::experiment {

using sim::Time;
using Timestamp = std::optional<Time>;

enum class Satellite : std::uint8_t { A, B };
enum class Link : std::uint8_t { AB, AG, BG };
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
constexpr std::string_view name(Satellite node) {
    return node == Satellite::A ? "A" : "B";
}
constexpr std::string_view name(Policy policy) {
    return policy == Policy::ecf ? "ecf" : "egd";
}

struct Interval {
    Link link;
    Time start;
    Time end;
};

struct Contact {
    Interval window;
    std::int64_t bitrate_bps;
    std::int64_t distance_m;
};

// Only this part of the environment is published to the scheduler.
struct Plan {
    Time horizon;
    std::map<Satellite, std::int64_t> compute_rate_units_per_second;
    std::vector<Contact> contacts;
};

// Version 1 fixes the input store at A and the required ground station at G.
struct Task {
    std::string id;
    Time submission;
    Time deadline;
    std::int64_t input_bytes;
    std::int64_t output_bytes;
    std::int64_t work_units;
};

struct Scenario {
    std::string name;
    Plan plan;
    std::vector<Task> tasks;
    std::vector<Interval> outages;
};

struct Decision {
    Satellite executor;
    Time input_ready;
    Time compute_finish;
    Timestamp delivery;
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
    std::int64_t wasted_bytes{};
    unsigned computations{};
    unsigned interruptions{};
    unsigned retries{};
    unsigned successful_retries{};
    unsigned accepted_results{};
};

Scenario read_scenario(std::istream& source);
std::vector<Result> simulate(const Scenario& scenario, Policy policy,
                             std::ostream* journal = nullptr);

} // namespace orbit::experiment
