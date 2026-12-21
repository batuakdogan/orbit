#include "orbit/cli.hpp"
#include "orbit/orbital.hpp"

#include <nlohmann/json.hpp>
#ifdef __APPLE__
#include <CommonCrypto/CommonDigest.h>
#else
#include <openssl/sha.h>
#endif

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <limits>
#include <set>
#include <string>

namespace orbit::cli {
namespace {
using namespace experiment;
using Json = nlohmann::json;
namespace fs = std::filesystem;
using Flags = std::map<std::string, std::string>;

Flags options(std::span<const char* const> args) {
    const std::string_view cmd = args.front();
    std::set<std::string> allowed{"--trace", "--dataset", "--json"};
    if (cmd != "trace")
        allowed.insert({"--config", "--seed", "--count", "--pair-bps"});
    if (cmd == "workload")
        allowed.insert("--output");
    if (cmd == "experiment")
        allowed.insert({"--journal", "--policy"});
    if (cmd == "benchmark" || cmd == "experiment")
        allowed.insert({"--event-budget", "--advance-us"});
    std::size_t pos = 1;
    if (cmd == "trace" || cmd == "workload") {
        const std::string sub = cmd == "trace" ? "inspect" : "generate";
        if (args.size() < 2 || args[1] != sub)
            throw UsageError("expected " + sub);
        ++pos;
    }
    Flags flags;
    while (pos < args.size()) {
        std::string flag = args[pos++];
        if (!allowed.erase(flag))
            throw UsageError("unsupported or repeated option " + flag);
        if (flag == "--json")
            flags[flag] = "true";
        else {
            if (pos == args.size() || std::string_view(args[pos]).starts_with("--") || !*args[pos])
                throw UsageError("missing value for " + flag);
            flags[flag] = args[pos++];
        }
    }
    if (cmd == "trace" ? !flags.contains("--trace") : !flags.contains("--config"))
        throw UsageError(cmd == "trace" ? "missing --trace" : "missing --config");
    if (cmd == "experiment" && flags["--policy"] != "ecf" && flags["--policy"] != "egd")
        throw UsageError("expected --policy ecf or egd");
    if (cmd == "workload" && !flags.contains("--output"))
        throw UsageError("missing --output");
    if (flags.contains("--event-budget") && flags.contains("--advance-us"))
        throw UsageError("choose one incremental execution mode");
    return flags;
}

std::uint64_t numeric(const Flags& flags, const std::string& key,
                      std::uint64_t limit = std::numeric_limits<std::uint64_t>::max()) {
    const auto& s = flags.at(key);
    std::uint64_t value{};
    const auto end = s.data() + s.size();
    const auto [ptr, error] = std::from_chars(s.data(), end, value);
    if (error != std::errc{} || ptr != end || value > limit || (value == 0 && key != "--seed"))
        throw UsageError("invalid value for " + key);
    return value;
}

std::string read_file(const std::string& path, std::size_t limit) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file)
        throw std::runtime_error("cannot open " + path);
    const std::streamoff bytes = file.tellg();
    if (bytes < 0 || static_cast<std::uint64_t>(bytes) > limit)
        throw std::runtime_error("invalid size for " + path);
    std::string data(static_cast<std::size_t>(bytes), '\0');
    if (!file.seekg(0).read(data.data(), static_cast<std::streamsize>(bytes)))
        throw std::runtime_error("cannot read " + path);
    return data;
}

std::ofstream open_output(const Flags& flags, const std::string& key) {
    const fs::path path = flags.at(key);
    if (fs::exists(path)) {
        for (const auto* input : {"--trace", "--dataset", "--config"})
            if (flags.contains(input) && fs::equivalent(path, flags.at(input)))
                throw UsageError("output must differ from all input files");
    }
    if (path.has_parent_path())
        fs::create_directories(path.parent_path());
    std::ofstream output;
    output.exceptions(std::ios::badbit | std::ios::failbit);
    output.open(path, std::ios::binary);
    return output;
}

std::string sha256(const std::string& data) {
    std::array<unsigned char, 32> digest{};
#ifdef __APPLE__
    if (data.size() > std::numeric_limits<CC_LONG>::max())
        throw std::length_error("SHA input too large");
    const auto* result = CC_SHA256(data.data(), static_cast<CC_LONG>(data.size()), digest.data());
#else
    const auto* result =
        SHA256(reinterpret_cast<const unsigned char*>(data.data()), data.size(), digest.data());
#endif
    if (!result)
        throw std::runtime_error("SHA-256 unavailable");
    constexpr std::string_view digits = "0123456789abcdef";
    std::string out;
    for (auto byte : digest) {
        out += digits[static_cast<unsigned>(byte) >> 4U];
        out += digits[static_cast<unsigned>(byte) & 15U];
    }
    return out;
}

void verify_dataset(const Trace& trace, std::string data) {
    // Strip the two manifest fields from Phase 4 canonical bytes. Re-encoding
    // floating point GP values through another JSON library can change their spelling.
    const auto prefix = "{\"dataset_id\":\"" + trace.dataset_id + "\",";
    const auto field = "\"sha256\":\"" + trace.dataset_sha256 + "\",";
    const auto pos = data.rfind(field);
    if (!data.starts_with(prefix) || pos == std::string::npos || !data.ends_with("}\n"))
        throw std::invalid_argument("expected matching canonical orbit.gp.v1 dataset");
    data.erase(pos, field.size());
    data.erase(1, prefix.size() - 1);
    if (sha256(data) != trace.dataset_sha256)
        throw std::invalid_argument("dataset SHA-256 mismatch");
    const auto doc = Json::parse(data);
    const auto& records = doc.at("records");
    if (doc.at("schema") != "orbit.gp.v1" || !records.is_array() ||
        records.size() != trace.satellites.size())
        throw std::invalid_argument("dataset schema or satellite count mismatch");
    for (std::size_t i = 0; i < records.size(); ++i) {
        const auto& id = records.at(i).at("elements").at("NORAD_CAT_ID");
        const auto value = id.is_string() ? id.get<std::string>() : id.dump();
        if (value != name(trace.satellites[i]))
            throw std::invalid_argument("dataset satellite ID mismatch");
    }
}

void execute(Session& session, const Flags& flags) {
    if (flags.contains("--event-budget")) {
        const auto budget = numeric(flags, "--event-budget");
        while (!session.finished())
            session.process(budget);
    } else if (flags.contains("--advance-us")) {
        const auto step = static_cast<std::int64_t>(
            numeric(flags, "--advance-us", std::numeric_limits<std::int64_t>::max()));
        const auto end = session.scenario().plan.horizon.us();
        if ((end - 1) / step >= 1'000'000)
            throw UsageError("more than one million increments");
        for (std::int64_t t = 0; t < end;) {
            t += std::min(step, end - t);
            session.advance(Time::from_us(t));
        }
    } else
        session.finish();
}

void print_summary(std::ostream& out, const Json& report) {
    const auto& trace = report.at("trace");
    out << "Geometry " << trace.at("dataset_id").get<std::string>()
        << " satellites=" << trace.at("catalog_ids").size() << " ground=" << trace.at("ground")
        << " pairs=" << trace.at("inter_satellite")
        << " station=" << trace.at("station").get<std::string>()
        << " start=" << trace.at("start_utc").get<std::string>()
        << " horizon_us=" << trace.at("horizon_us")
        << " dataset_verified=" << trace.at("dataset_verified") << '\n';
    if (!report.contains("model"))
        return;
    const auto& model = report.at("model");
    out << "Synthetic tasks=" << model.at("count") << " seed=" << model.at("seed")
        << " workload_sha256=" << report.at("workload_sha256").get<std::string>() << '\n';
    if (!report.contains("runs"))
        return;
    for (const auto& [key, r] : report.at("runs").items()) {
        out << key << " delivered=" << r.at("delivered") << " on_time=" << r.at("on_time")
            << " deadline_success=" << r.at("deadline_success")
            << " mean_us=" << r.at("latency_us").at("mean")
            << " p95_us=" << r.at("latency_us").at("p95")
            << " offload_rate=" << r.at("offloading_rate") << " events=" << r.at("events")
            << " seconds=" << report.at("performance").at(key).at("seconds") << '\n';
    }
    if (report.contains("paired")) {
        const auto& p = report.at("paired");
        out << "both=" << p.at("both") << " only_ecf=" << p.at("only_ecf")
            << " only_egd=" << p.at("only_egd") << " neither=" << p.at("neither")
            << " matched_mean_delta_us=" << p.at("matched_egd_minus_ecf_us").at("mean") << '\n';
    }
}
} // namespace

void orbital_command(std::span<const char* const> args, std::ostream& output) {
    const std::string_view cmd = args.front();
    auto flags = options(args);
    Configuration cfg;
    Json report{{"schema", "orbit.report.v1"}, {"version", ORBIT_VERSION}};
    if (cmd != "trace") {
        const auto text = read_file(flags.at("--config"), 65536);
        cfg = parse_configuration(text);
        report["configuration_sha256"] = sha256(text);
        flags.try_emplace("--trace", cfg.trace);
        if (flags.contains("--seed"))
            cfg.seed = numeric(flags, "--seed");
        if (flags.contains("--count"))
            cfg.count = static_cast<std::size_t>(numeric(flags, "--count", 10000));
        if (flags.contains("--pair-bps"))
            cfg.pair_bps = static_cast<std::int64_t>(
                numeric(flags, "--pair-bps", std::numeric_limits<std::int64_t>::max()));
    }
    const auto bytes = read_file(flags.at("--trace"), std::size_t{32} * 1024 * 1024);
    const auto trace = parse_trace(bytes);
    if (flags.contains("--dataset"))
        verify_dataset(trace, read_file(flags.at("--dataset"), std::size_t{1024} * 1024));
    report["trace"] = describe(trace);
    report["trace"]["dataset_verified"] = flags.contains("--dataset");
    report["trace"]["sha256"] = sha256(bytes);
    if (cmd != "trace") {
        const auto scenario = prepare(trace, cfg);
        const auto workload = workload_json(scenario, cfg.seed);
        report["model"] = assumptions(cfg, scenario);
        report["workload_sha256"] = sha256(workload);
        if (cmd == "workload") {
            auto file = open_output(flags, "--output");
            file << workload;
            file.close();
        } else {
            std::ofstream journal;
            if (flags.contains("--journal"))
                journal = open_output(flags, "--journal");
            std::map<Policy, std::unique_ptr<Session>> runs;
            for (auto policy : {Policy::ecf, Policy::egd}) {
                const std::string key{name(policy)};
                if (flags.contains("--policy") && flags.at("--policy") != key)
                    continue;
                const auto start = std::chrono::steady_clock::now();
                auto& session = runs[policy];
                session = std::make_unique<Session>(scenario, policy,
                                                    journal.is_open() ? &journal : nullptr);
                execute(*session, flags);
                const std::chrono::duration<double> elapsed =
                    std::chrono::steady_clock::now() - start;
                report["runs"][key] = metrics(*session);
                report["performance"][key] = {
                    {"seconds", elapsed.count()},
                    {"tasks_per_second",
                     elapsed.count() > 0 ? Json(static_cast<double>(cfg.count) / elapsed.count())
                                         : Json(nullptr)}};
            }
            if (journal.is_open())
                journal.close();
            if (runs.size() == 2)
                report["paired"] = paired(*runs.at(Policy::ecf), *runs.at(Policy::egd));
        }
    }
    if (flags.contains("--json"))
        output << report.dump() << '\n';
    else
        print_summary(output, report);
}
} // namespace orbit::cli
