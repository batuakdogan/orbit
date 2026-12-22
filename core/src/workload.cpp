#include "json_input.hpp"
#include "orbit/orbital.hpp"

#include <algorithm>
#include <random>
#include <sstream>

namespace orbit::experiment {
namespace {
using namespace input;
using Generator = std::mt19937_64;
constexpr std::int64_t max_payload = 1'000'000'000'000;
constexpr std::int64_t max_work = 100'000'000;
constexpr std::size_t max_tasks = 10'000;

Bounds bounds(const Json& v, std::int64_t limit, const std::string& key) {
    require(v.is_array() && v.size() == 2 && v.at(0).is_number_unsigned() &&
                v.at(1).is_number_unsigned() && v.at(0) > 0 && v.at(0) <= v.at(1) &&
                v.at(1) <= limit,
            "invalid distribution " + key);
    return {v.at(0).get<std::int64_t>(), v.at(1).get<std::int64_t>()};
}

// Reject the incomplete residue block. Only the standardized generator is library supplied.
std::uint64_t draw(Generator& gen, std::uint64_t n) {
    if (n == 0)
        throw std::invalid_argument("empty sampling interval");
    const auto threshold = (std::uint64_t{0} - n) % n;
    auto value = gen();
    while (value < threshold)
        value = gen();
    return value % n;
}
std::int64_t uniform(Generator& gen, Bounds range) {
    return range.low + static_cast<std::int64_t>(
                           draw(gen, static_cast<std::uint64_t>(range.high - range.low + 1)));
}

void check_config(const Configuration& cfg) {
    require(cfg.count > 0 && cfg.count <= max_tasks, "count must be 1..10000");
    require(cfg.first < cfg.cutoff && cfg.deadline.us() > 0 &&
                cfg.cutoff + cfg.deadline <= cfg.horizon,
            "submission cutoff plus deadline must fit observation horizon");
    require(cfg.pair_bps > 0 && cfg.ground_bps > 0, "bitrates must be positive");
    require(!cfg.rates.empty() && std::ranges::all_of(cfg.rates, [](auto r) { return r > 0; }),
            "expected positive CPU rates");
    require(!cfg.profiles.empty(), "empty workload profiles");
    for (const auto& p : cfg.profiles) {
        for (auto b : {p.input_bytes, p.output_bytes, p.work_units})
            require(b.low > 0 && b.low <= b.high && b.high <= max_payload,
                    "invalid task size range");
        require(p.work_units.high <= max_work, "work requirement exceeds 100000000 units");
    }
}

std::vector<Task> generate(const Configuration& cfg, const std::vector<Satellite>& sources) {
    Generator times(cfg.seed), nodes(cfg.seed + 1), choices(cfg.seed + 2), inputs(cfg.seed + 3),
        outputs(cfg.seed + 4), work(cfg.seed + 5);
    std::vector<Task> tasks;
    tasks.reserve(cfg.count);
    for (std::size_t i = 0; i < cfg.count; ++i) {
        const auto start = Time::from_us(uniform(times, {cfg.first.us(), cfg.cutoff.us() - 1}));
        const auto source = sources.at(static_cast<std::size_t>(draw(nodes, sources.size())));
        const auto& p =
            cfg.profiles.at(static_cast<std::size_t>(draw(choices, cfg.profiles.size())));
        tasks.push_back({"T" + std::to_string(i + 1), start, start + cfg.deadline,
                         uniform(inputs, p.input_bytes), uniform(outputs, p.output_bytes),
                         uniform(work, p.work_units), source, cfg.station, p.id});
    }
    std::ranges::stable_sort(tasks, {}, &Task::submission);
    return tasks;
}

std::vector<Task> replay(std::string_view bytes, const Configuration& cfg,
                         const std::vector<Satellite>& sources) {
    require(bytes.size() <= std::size_t{4} * 1024 * 1024, "workload exceeds 4 MiB");
    std::istringstream stream{std::string{bytes}};
    const auto doc = parse(stream);
    fields(doc, {"schema", "seed", "tasks"});
    require(doc.at("schema") == "orbit.workload.v1", "unsupported workload schema");
    require(doc.at("seed").is_number_unsigned() && doc.at("seed").get<std::uint64_t>() == cfg.seed,
            "workload seed mismatch");
    const auto& rows = doc.at("tasks");
    require(rows.is_array() && rows.size() == cfg.count, "workload count mismatch");
    std::vector<Task> tasks;
    tasks.reserve(cfg.count);
    std::set<std::string> ids;
    for (const auto& row : rows) {
        fields(row, {"id", "source", "destination", "profile", "submission_us", "deadline_us",
                     "input_bytes", "output_bytes", "work_units"});
        const auto id = row.at("id").get<std::string>();
        require(identifier(id) && id.size() <= 64 && ids.insert(id).second,
                "invalid or duplicate task id");
        const auto source = integer(row, "source");
        require(source <= static_cast<std::int64_t>(Satellite::max_catalog) &&
                    std::ranges::find(sources, static_cast<Satellite>(source)) != sources.end() &&
                    row.at("destination") == cfg.station,
                "invalid workload endpoints");
        const auto start = Time::from_us(integer(row, "submission_us"));
        require(start >= cfg.first && start < cfg.cutoff &&
                    (tasks.empty() || start >= tasks.back().submission) &&
                    start + cfg.deadline == Time::from_us(integer(row, "deadline_us")),
                "invalid workload submission order or deadline");
        const auto profile =
            std::ranges::find(cfg.profiles, row.at("profile").get<std::string>(), &Profile::id);
        require(profile != cfg.profiles.end(), "unknown workload profile");
        const auto quantity = [&](const char* key, Bounds range) {
            const auto value = integer(row, key);
            require(value >= range.low && value <= range.high,
                    std::string{key} + " outside profile");
            return value;
        };
        tasks.push_back({id, start, start + cfg.deadline,
                         quantity("input_bytes", profile->input_bytes),
                         quantity("output_bytes", profile->output_bytes),
                         quantity("work_units", profile->work_units),
                         static_cast<Satellite>(source), cfg.station, profile->id});
    }
    return tasks;
}
} // namespace

Configuration parse_configuration(std::string_view bytes) {
    require(bytes.size() <= 65536, "configuration exceeds 64 KiB");
    std::istringstream stream{std::string{bytes}};
    const auto doc = parse(stream);
    fields(doc, {"schema", "synthetic", "trace", "station", "horizon_us", "policies",
                 "communication", "rates_units_s", "seed", "count", "first_us", "cutoff_us",
                 "deadline_us", "sources", "profiles"});
    require(doc.at("schema") == "orbit.experiment.v1" && doc.at("synthetic") == true &&
                doc.at("policies") == Json::array({"ecf", "egd"}),
            "expected synthetic orbit.experiment.v1 with ecf and egd");
    Configuration cfg;
    cfg.trace = doc.at("trace").get<std::string>();
    cfg.station = doc.at("station").get<std::string>();
    require(!cfg.trace.empty() && cfg.trace.find('\0') == std::string::npos &&
                identifier(cfg.station),
            "invalid trace or station");
    cfg.horizon = Time::from_us(integer(doc, "horizon_us"));
    cfg.first = Time::from_us(integer(doc, "first_us"));
    cfg.cutoff = Time::from_us(integer(doc, "cutoff_us"));
    cfg.deadline = sim::Duration::from_us(integer(doc, "deadline_us"));
    require(doc.at("seed").is_number_unsigned(), "expected unsigned seed");
    cfg.seed = doc.at("seed").get<std::uint64_t>();
    const auto count = integer(doc, "count");
    require(count <= static_cast<std::int64_t>(max_tasks), "count exceeds 10000");
    cfg.count = static_cast<std::size_t>(count);
    const auto& comm = doc.at("communication");
    fields(comm, {"pair_bps", "ground_bps", "duplex", "terminal", "max_tx", "max_rx"});
    require(comm.at("duplex") == "half" && comm.at("terminal") == "per_link" &&
                integer(comm, "max_tx") == 1 && integer(comm, "max_rx") == 1,
            "expected one half-duplex terminal per link");
    cfg.pair_bps = integer(comm, "pair_bps");
    cfg.ground_bps = integer(comm, "ground_bps");
    const auto& rates = doc.at("rates_units_s");
    require(rates.is_array() && rates.size() <= 20, "expected up to 20 rates");
    for (const auto& rate : rates) {
        require(rate.is_number_unsigned() && rate <= 1'000'000'000, "invalid processor rate");
        cfg.rates.push_back(rate.get<std::int64_t>());
    }
    const auto& sources = doc.at("sources");
    if (sources != "all") {
        require(sources.is_array() && !sources.empty(), "expected source array or all");
        for (const auto& source : sources) {
            require(source.is_number_unsigned() && source > 0 &&
                        source <= static_cast<std::uint64_t>(Satellite::max_catalog),
                    "invalid source ID");
            const auto node = static_cast<Satellite>(source.get<std::int32_t>());
            require(std::ranges::find(cfg.sources, node) == cfg.sources.end(),
                    "duplicate source ID");
            cfg.sources.push_back(node);
        }
    }
    const auto& profiles = doc.at("profiles");
    require(profiles.is_array() && profiles.size() <= 32, "expected up to 32 profiles");
    std::set<std::string> ids;
    for (const auto& p : profiles) {
        fields(p, {"id", "input_bytes", "output_bytes", "work_units"});
        const auto id = p.at("id").get<std::string>();
        require(identifier(id) && id.size() <= 64 && ids.insert(id).second,
                "invalid or duplicate profile");
        cfg.profiles.push_back({id, bounds(p.at("input_bytes"), max_payload, "input_bytes"),
                                bounds(p.at("output_bytes"), max_payload, "output_bytes"),
                                bounds(p.at("work_units"), max_work, "work_units")});
    }
    check_config(cfg);
    return cfg;
}

Scenario prepare(const Trace& trace, const Configuration& cfg,
                 std::optional<std::string_view> workload) {
    check_config(cfg);
    require(cfg.horizon <= trace.horizon && cfg.station == trace.station,
            "trace horizon too short or station mismatch");
    require(cfg.rates.size() <= trace.satellites.size(), "more CPU rates than satellites");
    Scenario scenario;
    scenario.name = "orbital";
    auto& plan = scenario.plan;
    plan.station = cfg.station;
    plan.horizon = cfg.horizon;
    for (std::size_t i = 0; i < trace.satellites.size(); ++i)
        plan.compute_rate_units_per_second.emplace(trace.satellites[i],
                                                   cfg.rates[i % cfg.rates.size()]);
    for (auto node : cfg.sources)
        require(plan.compute_rate_units_per_second.contains(node),
                "unknown workload source " + name(node));
    for (const auto& g : trace.windows) {
        plan.contacts.push_back(
            {g.window, g.window.link.second ? cfg.pair_bps : cfg.ground_bps, 0, g.samples});
    }
    const auto& sources = cfg.sources.empty() ? trace.satellites : cfg.sources;
    scenario.tasks = workload ? replay(*workload, cfg, sources) : generate(cfg, sources);
    return scenario;
}

std::string workload_json(const Scenario& scenario, std::uint64_t seed) {
    Json rows = Json::array();
    for (const auto& t : scenario.tasks) {
        rows.push_back({{"id", t.id},
                        {"source", t.source},
                        {"destination", t.destination},
                        {"profile", t.profile},
                        {"submission_us", t.submission.us()},
                        {"deadline_us", t.deadline.us()},
                        {"input_bytes", t.input_bytes},
                        {"output_bytes", t.output_bytes},
                        {"work_units", t.work_units}});
    }
    return Json{{"schema", "orbit.workload.v1"}, {"seed", seed}, {"tasks", std::move(rows)}}
               .dump() +
           "\n";
}

Json assumptions(const Configuration& cfg, const Scenario& scenario) {
    Json rates = Json::object();
    for (const auto& [node, rate] : scenario.plan.compute_rate_units_per_second)
        rates[name(node)] = rate;
    return {{"synthetic", true},
            {"seed", cfg.seed},
            {"count", cfg.count},
            {"pair_bps", cfg.pair_bps},
            {"ground_bps", cfg.ground_bps},
            {"rates_units_s", rates},
            {"horizon_us", cfg.horizon.us()},
            {"first_us", cfg.first.us()},
            {"cutoff_us", cfg.cutoff.us()},
            {"deadline_us", cfg.deadline.us()},
            {"channel", "one half-duplex FIFO per pair, one FIFO per downlink"},
            {"range", "linear ceiling meters at start"},
            {"cpu", "assignment FIFO"},
            {"generator", "mt19937_64-rejection-v1"}};
}
} // namespace orbit::experiment
