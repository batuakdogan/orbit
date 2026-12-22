#pragma once

#include "orbit/experiment.hpp"
#include <nlohmann/json_fwd.hpp>

namespace orbit::experiment {

struct Geometry {
    Interval window;
    std::vector<RangeSample> samples;
};
struct Trace {
    std::string dataset_id, dataset_sha256, start_utc, station;
    Time horizon;
    std::vector<Satellite> satellites;
    std::vector<Geometry> windows;
};

Trace parse_trace(std::string_view bytes);

struct Bounds {
    std::int64_t low, high;
};
struct Profile {
    std::string id;
    Bounds input_bytes, output_bytes, work_units;
};

struct Configuration {
    std::string trace, station;
    Time horizon, first, cutoff;
    sim::Duration deadline;
    std::int64_t pair_bps{}, ground_bps{};
    std::vector<std::int64_t> rates;
    std::vector<Satellite> sources;
    std::vector<Profile> profiles;
    std::uint64_t seed{};
    std::size_t count{};
};

Configuration parse_configuration(std::string_view bytes);
Scenario prepare(const Trace& trace, const Configuration& config,
                 std::optional<std::string_view> workload = std::nullopt);
nlohmann::json task_report(const Result& task);
std::string workload_json(const Scenario& scenario, std::uint64_t seed);
nlohmann::json metrics(const Session& session, Observation at = Observation::last_event);
nlohmann::json paired(const Session& ecf, const Session& egd);
nlohmann::json describe(const Trace& trace);
nlohmann::json assumptions(const Configuration& config, const Scenario& scenario);

} // namespace orbit::experiment
