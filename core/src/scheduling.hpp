#pragma once

#include "orbit/experiment.hpp"

namespace orbit::experiment {

constexpr Link downlink(Satellite node) {
    return node == Satellite::A ? Link::AG : Link::BG;
}

struct Slot {
    Time start;
    Time arrival;
    std::int64_t bitrate_bps;
};

sim::Duration computation(const Plan& plan, Satellite node, const Task& task);
sim::Duration transfer_duration(const Contact& contact, std::int64_t bytes);
std::int64_t serialized_bytes(const Slot& slot, Time stop, std::int64_t bytes);
std::optional<Slot> next_slot(const Plan& plan, Link link, Time ready, std::int64_t bytes);

// A missing timestamp means the resource has no known release within the plan.
struct Snapshot {
    const Plan& plan;
    Time now;
    std::map<Satellite, Time> cpu;
    std::map<Link, Timestamp> links;
};

Timestamp predict_arrival(const Snapshot& view, Link link, Time ready, std::int64_t bytes);
Decision choose(const Snapshot& view, const Task& task, Policy policy);
void validate(const Scenario& scenario);

} // namespace orbit::experiment
