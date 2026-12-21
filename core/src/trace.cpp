#include "json_input.hpp"
#include "orbit/orbital.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <sstream>

namespace orbit::experiment {
namespace {
using namespace input;

double number(const Json& value, double low, double high, const std::string& label) {
    require(value.is_number(), label + " requires a number");
    const auto x = value.get<double>();
    require(std::isfinite(x) && low <= x && x <= high, "out of bounds " + label);
    return x;
}

void check_epoch(const std::string& epoch) {
    constexpr std::string_view pattern = "dddd-dd-ddTdd:dd:dd.ddddddZ";
    require(epoch.size() == pattern.size(), "expected canonical UTC start_utc with microseconds");
    for (std::size_t i = 0; i < pattern.size(); ++i) {
        const auto c = epoch[i];
        require(pattern[i] == 'd' ? c >= '0' && c <= '9' : pattern[i] == c, "invalid start_utc");
    }
    const auto part = [&](std::size_t pos) {
        return static_cast<unsigned>(std::stoi(epoch.substr(pos, 2)));
    };
    using namespace std::chrono;
    const year_month_day day_value{year{std::stoi(epoch.substr(0, 4))}, month{part(5)},
                                   day{part(8)}};
    require(day_value.ok() && day_value.year() != year{0} && part(11) < 24 && part(14) < 60 &&
                part(17) < 60,
            "invalid UTC date or time");
}

void check_model(const Json& model) {
    const Json expected{
        {"propagation", "SGP4 WGS72"},
        {"native", "TEME"},
        {"intermediate", "GCRS"},
        {"geometry", "ITRS"},
        {"time_data", "Skyfield builtin"},
        {"polar_motion", false},
        {"refraction", false},
        {"earth", "WGS84"},
        {"semi_axes_m", {6378137., 6378137., 6356752.314245179}},
        {"clearance", "expand axes"},
        {"tangency_guard", 1e-12},
        {"light_speed_m_s", 299792458},
        {"intervals", "[start_us,end_us)"},
        {"search", "grid-extrema-bisection-v1"},
        {"tolerance_us", 1000},
        {"range_model", "ceiling meters at endpoints and grid ticks"},
        {"units", {{"time", "us"}, {"range", "m"}, {"angle", "deg"}, {"speed", "m/s"}}},
        {"symmetric_pairs", true}};
    for (const auto& [key, value] : expected.items())
        require(model.at(key) == value, "unsupported trace model." + key);
    require(model.size() == expected.size(), "unknown model field");
}

struct Limits {
    std::int64_t step;
    double mask;
    double max_range;
};

Limits settings(Trace& trace, const Json& cfg) {
    fields(cfg, {"clearance_m", "horizon_us", "max_age_days", "max_range_m", "station", "step_s"});
    const auto& station = cfg.at("station");
    fields(station, {"height_m", "id", "latitude_deg", "longitude_deg", "mask_deg"});
    trace.station = station.at("id").get<std::string>();
    require(identifier(trace.station) && trace.station.size() <= 64 &&
                trace.station.find_first_of(
                    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz") == 0,
            "invalid station id");
    number(station.at("latitude_deg"), -90, 90, "latitude_deg");
    number(station.at("longitude_deg"), -180, 180, "longitude_deg");
    number(station.at("height_m"), -500, 10000, "height_m");
    number(cfg.at("clearance_m"), 0, 1e7, "clearance_m");
    number(cfg.at("max_age_days"), 1e-6, 365, "max_age_days");
    const auto step = integer(cfg, "step_s");
    const auto horizon = integer(cfg, "horizon_us");
    require(step >= 1 && step <= 120 && horizon > 0 && horizon <= 172'800'000'000 &&
                horizon <= step * 20'000'000'000,
            "invalid trace horizon_us or step_s");
    trace.horizon = Time::from_us(horizon);
    return {step * 1'000'000, number(station.at("mask_deg"), 0, 90, "mask_deg"),
            std::ceil(number(cfg.at("max_range_m"), 1, 1e8, "max_range_m"))};
}

Satellite catalog(const Json& id) {
    require(id.is_number_unsigned() && id >= 1 &&
                id <= static_cast<std::uint64_t>(Satellite::max_catalog),
            "invalid satellite catalog ID");
    return static_cast<Satellite>(id.get<std::int32_t>());
}

Link endpoints(const Json& row, bool pair, const Trace& trace, const Limits& limits) {
    const auto known = [&](const Json& id) {
        auto node = catalog(id);
        require(std::ranges::binary_search(trace.satellites, node),
                "unknown satellite " + name(node));
        return node;
    };
    if (pair) {
        fields(row, {"pair", "start_us", "end_us", "duration_us", "samples"});
        const auto& ids = row.at("pair");
        require(ids.is_array() && ids.size() == 2, "expected two IDs in pair");
        const auto a = known(ids.at(0)), b = known(ids.at(1));
        require(a < b, "pair IDs must be strictly ascending");
        return pair_link(a, b);
    }
    fields(row, {"catalog_id", "station_id", "max_elevation_deg", "start_us", "end_us",
                 "duration_us", "samples"});
    require(row.at("station_id") == trace.station, "unknown ground station");
    number(row.at("max_elevation_deg"), limits.mask, 90, "max_elevation_deg");
    return downlink(known(row.at("catalog_id")));
}

void read_group(Trace& trace, const Json& rows, bool pair, const Limits& limits,
                std::size_t& budget) {
    require(rows.is_array(), "expected contact array");
    std::optional<Interval> previous;
    for (const auto& row : rows) {
        const auto link = endpoints(row, pair, trace, limits);
        const auto start = integer(row, "start_us"), end = integer(row, "end_us");
        require(start < end && end <= trace.horizon.us() &&
                    end - start == integer(row, "duration_us"),
                "invalid duration or out-of-horizon window at " + std::to_string(start));
        require(!previous || link > previous->link ||
                    (link == previous->link && start >= previous->end.us()),
                "unordered or overlapping contacts");
        previous = Interval{link, Time::from_us(start), Time::from_us(end)};
        auto& g = trace.windows.emplace_back(Geometry{*previous, {}});
        const auto& samples = row.at("samples");
        require(samples.is_array() && samples.size() >= 2 && samples.size() <= budget,
                "invalid range sample count");
        budget -= samples.size();
        auto expected = start;
        for (const auto& sample : samples) {
            fields(sample, {"at_us", "range_m", "delay_us"});
            const auto tick = integer(sample, "at_us"), r = integer(sample, "range_m");
            require(tick == expected,
                    "missing, duplicate or off-grid range sample at " + std::to_string(tick));
            require(r > 0 && r <= 10'000'000'000 &&
                        (!pair || static_cast<double>(r) <= limits.max_range),
                    "invalid range_m");
            require(integer(sample, "delay_us") == (r * 1'000'000 + 299'792'457) / 299'792'458,
                    "delay_us inconsistent with range_m");
            if (!g.samples.empty()) {
                const auto& last = g.samples.back();
                require(last.meters - r <= 299 * (tick - last.at.us()),
                        "invalid range approach speed");
            }
            g.samples.push_back({Time::from_us(tick), r});
            expected = tick == end ? -1 : std::min(end, (tick / limits.step + 1) * limits.step);
        }
        require(expected == -1, "missing closing sample");
    }
}
} // namespace

Trace parse_trace(std::string_view bytes) {
    require(bytes.size() <= std::size_t{32} * 1024 * 1024, "trace exceeds 32 MiB");
    std::istringstream stream{std::string{bytes}};
    const auto doc = parse(stream);
    fields(doc, {"schema", "dataset_id", "dataset_sha256", "software", "start_utc", "catalog_ids",
                 "settings", "model", "ground_only", "ground", "inter_satellite",
                 "sampled_separation_m"});
    require(doc.at("schema") == "orbit.contacts.v1", "unsupported trace schema");
    check_model(doc.at("model"));
    Trace trace;
    trace.dataset_id = doc.at("dataset_id").get<std::string>();
    trace.dataset_sha256 = doc.at("dataset_sha256").get<std::string>();
    const auto& digest = trace.dataset_sha256;
    require(digest.size() == 64 &&
                digest.find_first_not_of("0123456789abcdef") == std::string::npos &&
                trace.dataset_id == "gp-" + digest.substr(0, 16),
            "inconsistent dataset_id or dataset_sha256");
    trace.start_utc = doc.at("start_utc").get<std::string>();
    check_epoch(trace.start_utc);
    const auto& software = doc.at("software");
    fields(software, {"python", "numpy", "sgp4", "skyfield"});
    for (const auto& value : software)
        require(value.is_string() && !value.get_ref<const std::string&>().empty(),
                "missing software version");
    const auto limits = settings(trace, doc.at("settings"));
    const auto& ids = doc.at("catalog_ids");
    require(ids.is_array() && !ids.empty() && ids.size() <= 20, "expected 1..20 satellite IDs");
    for (const auto& id : ids) {
        const auto node = catalog(id);
        require(trace.satellites.empty() || trace.satellites.back() < node,
                "unordered or duplicate satellite IDs");
        trace.satellites.push_back(node);
    }
    const auto& bounds = doc.at("sampled_separation_m");
    if (doc.at("ground_only").get<bool>() || ids.size() == 1) {
        require(bounds.is_null() && doc.at("inter_satellite").empty(), "unexpected pair data");
    } else {
        require(bounds.is_array() && bounds.size() == 2, "invalid sampled separation bounds");
        const auto low = number(bounds.at(0), 0, 1e10, "minimum separation");
        number(bounds.at(1), low, 1e10, "maximum separation");
    }
    std::size_t budget = 100'000;
    read_group(trace, doc.at("ground"), false, limits, budget);
    read_group(trace, doc.at("inter_satellite"), true, limits, budget);
    return trace;
}

Json describe(const Trace& trace) {
    const auto ground = std::ranges::count_if(
        trace.windows, [](const Geometry& g) { return !g.window.link.second; });
    return {{"dataset_id", trace.dataset_id},
            {"dataset_sha256", trace.dataset_sha256},
            {"start_utc", trace.start_utc},
            {"station", trace.station},
            {"horizon_us", trace.horizon.us()},
            {"catalog_ids", trace.satellites},
            {"ground", ground},
            {"inter_satellite", trace.windows.size() - static_cast<std::size_t>(ground)}};
}
} // namespace orbit::experiment
