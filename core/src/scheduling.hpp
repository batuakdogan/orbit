#pragma once

#include "orbit/experiment.hpp"
#include <set>

namespace orbit::experiment {

sim::Duration computation(const Plan& plan, Satellite node, const Task& task);
sim::Duration transfer_duration(const Contact& contact, Time start, std::int64_t bytes);

// A missing timestamp means the resource has no known release within the plan.
struct Snapshot {
    const Plan& plan;
    const ContactIndex& index;
    Time now;
    std::map<Satellite, Time> cpu;
    std::map<Link, Timestamp> links;
    std::set<Satellite> unavailable{};
};

Timestamp predict_arrival(const Snapshot& view, Link link, Time ready, std::int64_t bytes);
std::optional<Decision> choose(const Snapshot& view, const Task& task, Policy policy,
                               std::vector<Projection>* audit);
void validate(const Scenario& scenario);

} // namespace orbit::experiment
