#include "scheduling.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <initializer_list>
#include <istream>
#include <limits>
#include <set>
#include <stdexcept>

namespace orbit::experiment {
namespace {
using Json = nlohmann::json;

void require(bool condition, const std::string& message) {
    if (!condition) {
        throw std::invalid_argument(message);
    }
}

void fields(const Json& object, std::initializer_list<const char*> keys) {
    require(object.is_object(), "expected JSON object");
    for (const auto* key : keys) {
        require(object.contains(key), std::string{"missing field: "} + key);
    }
    require(object.size() == keys.size(), "unexpected scenario field");
}

std::int64_t integer(const Json& object, const char* key) {
    const auto& value = object.at(key);
    require(value.is_number_unsigned() &&
                value.get<std::uint64_t>() <= std::numeric_limits<std::int64_t>::max(),
            std::string{key} + " must be a nonnegative signed 64-bit integer");
    return value.get<std::int64_t>();
}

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

bool identifier(std::string_view value) {
    constexpr std::string_view allowed =
        "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-";
    return !value.empty() && value.find_first_not_of(allowed) == std::string_view::npos;
}

Json parse(std::istream& source) {
    // The default DOM parser would silently overwrite earlier values for a repeated key.
    std::vector<std::set<std::string>> keys;
    return Json::parse(source, [&](int depth, Json::parse_event_t event, const Json& value) {
        require(depth <= 8, "scenario nesting too deep");
        if (event == Json::parse_event_t::object_start) {
            keys.emplace_back();
        } else if (event == Json::parse_event_t::key) {
            const auto& key = value.get_ref<const std::string&>();
            require(keys.back().insert(key).second, "duplicate JSON field: " + key);
        } else if (event == Json::parse_event_t::object_end) {
            keys.pop_back();
        }
        return true;
    });
}
} // namespace

void validate(const Scenario& scenario) {
    require(identifier(scenario.name), "invalid scenario name");
    const auto& plan = scenario.plan;
    require(plan.horizon > Time{}, "horizon_us must be positive");
    for (auto node : {Satellite::A, Satellite::B}) {
        require(plan.compute_rate_units_per_second.at(node) > 0, "compute rate must be positive");
    }
    std::map<Link, Time> ends;
    for (const auto& contact : plan.contacts) {
        check_interval(contact.window, ends);
        require(contact.bitrate_bps > 0, "bitrate_bps must be positive");
        require(contact.distance_m >= 0, "distance_m cannot be negative");
    }
    ends.clear();
    for (const auto& outage : scenario.outages) {
        check_interval(outage, ends);
    }

    require(!scenario.tasks.empty(), "expected at least one task");
    std::set<std::string> ids;
    for (const auto& task : scenario.tasks) {
        require(identifier(task.id) && ids.insert(task.id).second, "invalid or repeated task id");
        require(task.submission <= plan.horizon && task.submission <= task.deadline,
                "submission_us exceeds horizon_us or deadline_us");
        require(task.input_bytes > 0 && task.output_bytes > 0 && task.work_units > 0,
                "input_bytes, output_bytes and work_units must be positive");
        for (auto node : {Satellite::A, Satellite::B}) {
            (void)(task.submission + computation(plan, node, task));
        }
        for (const auto& contact : plan.contacts) {
            (void)transfer_duration(contact, contact.window.link == Link::AB ? task.input_bytes
                                                                             : task.output_bytes);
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
