#include "scheduling.hpp"

#include "json_input.hpp"

#include <algorithm>
#include <initializer_list>
#include <istream>
#include <limits>
#include <set>
#include <stdexcept>

namespace orbit::experiment {
namespace {
using namespace input;

Link link(const Json& value) {
    if (value.at("source") == "A" && value.at("destination") == "B") {
        return Link::AB;
    }
    if (value.at("source") == "A" && value.at("destination") == "G") {
        return Link::AG;
    }
    if (value.at("source") == "B" && value.at("destination") == "G") {
        return Link::BG;
    }
    throw std::invalid_argument("supported links are A->B, A->G and B->G");
}

Interval interval(const Json& value) {
    return {link(value), Time::from_us(integer(value, "start_us")),
            Time::from_us(integer(value, "end_us"))};
}

void check_interval(const Interval& window, std::map<Link, Time>& ends) {
    require(window.start < window.end, "end_us must exceed start_us");
    auto& previous = ends[window.link];
    require(previous <= window.start, "unordered or overlapping intervals on the same link");
    previous = window.end;
}

} // namespace

void validate(const Scenario& scenario) {
    require(identifier(scenario.name), "invalid scenario name");
    const auto& plan = scenario.plan;
    require(plan.horizon > Time{}, "horizon_us must be positive");
    const auto& rates = plan.compute_rate_units_per_second;
    require(!rates.empty() && identifier(plan.station), "missing processors or ground station");
    for (const auto& [node, rate] : rates) {
        require(rate > 0, "compute rate must be positive");
    }
    const auto valid_link = [&](Link edge) {
        require(rates.contains(edge.first) &&
                    (!edge.second || (edge.first < *edge.second && rates.contains(*edge.second))),
                "unknown or noncanonical link");
    };
    std::map<Link, Time> ends;
    for (const auto& contact : plan.contacts) {
        valid_link(contact.window.link);
        check_interval(contact.window, ends);
        require(contact.bitrate_bps > 0, "bitrate_bps must be positive");
        require(contact.distance_m >= 0, "distance_m cannot be negative");
    }
    ends.clear();
    for (const auto& outage : scenario.outages) {
        valid_link(outage.link);
        check_interval(outage, ends);
    }

    require(scenario.faults.size() <= 16, "at most 16 injected faults");
    std::map<std::pair<FaultKind, Link>, Time> previous;
    for (const auto& f : scenario.faults) {
        valid_link(f.target);
        const auto key = std::pair{f.kind, f.target};
        require(f.start < plan.horizon &&
                    (!f.end || (*f.end > f.start && *f.end <= plan.horizon)) &&
                    (!previous.contains(key) || previous.at(key) < f.start),
                "invalid or overlapping fault interval");
        previous[key] = f.end.value_or(plan.horizon);
        if (f.kind == FaultKind::cpu || f.kind == FaultKind::satellite)
            require(!f.target.second, "expected satellite");
        if (f.kind == FaultKind::bandwidth) {
            require(f.rate > 0, "expected positive cap");
            for (const auto& c : plan.contacts)
                if (c.window.link == f.target)
                    require(f.rate < c.bitrate_bps, "cap must reduce nominal rate");
        } else
            require(!f.rate, "unexpected cap");
    }

    require(!scenario.tasks.empty(), "expected at least one task");
    std::int64_t largest_input = 0, largest_output = 0;
    std::set<std::string> ids;
    for (const auto& task : scenario.tasks) {
        require(identifier(task.id) && ids.insert(task.id).second, "invalid or repeated task id");
        require(task.submission <= plan.horizon && task.submission <= task.deadline,
                "submission_us exceeds horizon_us or deadline_us");
        require(task.input_bytes > 0 && task.output_bytes > 0 && task.work_units > 0,
                "input_bytes, output_bytes and work_units must be positive");
        require(rates.contains(task.source) && task.destination == plan.station,
                "unknown task source or destination");
        for (const auto& [node, rate] : rates) {
            (void)(task.submission + computation(plan, node, task));
        }
        largest_input = std::max(largest_input, task.input_bytes);
        largest_output = std::max(largest_output, task.output_bytes);
    }
    // Check scaling once per channel window, independent of the task count.
    for (const auto& contact : plan.contacts) {
        if (contact.samples.empty()) {
            (void)transfer_duration(contact, contact.window.start,
                                    contact.window.link.second ? largest_input : largest_output);
        }
    }
}

Scenario read_scenario(std::istream& source) {
    const auto root = parse(source);
    fields(root, {"version", "synthetic", "name", "horizon_us", "compute_rate_units_per_second",
                  "tasks", "contacts", "outages"});
    require(integer(root, "version") == 1, "unsupported scenario version");
    require(root.at("synthetic") == true, "synthetic must be true");
    Scenario scenario;
    scenario.name = root.at("name").get<std::string>();
    auto& plan = scenario.plan;
    plan.horizon = Time::from_us(integer(root, "horizon_us"));
    const auto& rates = root.at("compute_rate_units_per_second");
    fields(rates, {"A", "B"});
    plan.compute_rate_units_per_second = {{Satellite::A, integer(rates, "A")},
                                          {Satellite::B, integer(rates, "B")}};
    for (const auto* key : {"tasks", "contacts", "outages"}) {
        require(root.at(key).is_array(), std::string{key} + " must be an array");
    }
    for (const auto& task : root.at("tasks")) {
        fields(task, {"id", "source", "destination", "submission_us", "deadline_us", "input_bytes",
                      "output_bytes", "work_units"});
        require(task.at("source") == "A" && task.at("destination") == "G",
                "task requires source A and destination G");
        scenario.tasks.push_back(
            {task.at("id").get<std::string>(), Time::from_us(integer(task, "submission_us")),
             Time::from_us(integer(task, "deadline_us")), integer(task, "input_bytes"),
             integer(task, "output_bytes"), integer(task, "work_units")});
    }
    for (const auto& contact : root.at("contacts")) {
        fields(contact,
               {"source", "destination", "start_us", "end_us", "bitrate_bps", "distance_m"});
        plan.contacts.push_back(
            {interval(contact), integer(contact, "bitrate_bps"), integer(contact, "distance_m")});
    }
    for (const auto& outage : root.at("outages")) {
        fields(outage, {"source", "destination", "start_us", "end_us"});
        scenario.outages.push_back(interval(outage));
    }
    // Equal-time events get journal sequence numbers in manifest order.
    std::ranges::stable_sort(plan.contacts, {}, [](const Contact& c) { return c.window.start; });
    std::ranges::stable_sort(scenario.outages, {}, &Interval::start);
    validate(scenario);
    return scenario;
}
} // namespace orbit::experiment
