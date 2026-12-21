#include "orbit/cli.hpp"
#include "orbit/experiment.hpp"

#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <optional>
#include <ostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace orbit::cli {
namespace {
using namespace experiment;
using Json = nlohmann::json;

constexpr std::string_view usage =
    "Usage: orbit --help | --version\n"
    "       orbit simulate --scenario FILE --policy ecf|egd [--journal FILE] [--json]\n"
    "       orbit compare --scenario FILE [--json]\n"
    "       orbit trace inspect --trace FILE [--dataset FILE] [--json]\n"
    "       orbit workload generate --config FILE --output FILE [options]\n"
    "       orbit experiment --config FILE --policy ecf|egd [--journal FILE] [options]\n"
    "       orbit benchmark --config FILE [options]\n"
    "Options: --trace FILE --dataset FILE --seed N --count N --pair-bps N --json\n"
    "Execution: --advance-us N or --event-budget N\n";

struct Options {
    std::string scenario;
    std::optional<Policy> policy;
    std::string journal;
    bool json{};
};

Options parse(std::span<const char* const> args) {
    if (args.empty()) {
        throw UsageError("expected a command or option");
    }
    const std::string_view command{args.front()};
    if (command != "simulate" && command != "compare") {
        throw UsageError("unknown command or extra arguments for '" + std::string{command} + "'");
    }
    Options options;
    for (std::size_t i = 1; i < args.size(); ++i) {
        const std::string flag{args[i]};
        if (flag == "--json" && !options.json) {
            options.json = true;
            continue;
        }
        ++i;
        if (i == args.size() || std::string_view{args[i]}.starts_with("--") || *args[i] == '\0') {
            throw UsageError("unknown option or missing value for '" + flag + "'");
        }
        const std::string value{args[i]};
        if (flag == "--scenario" && options.scenario.empty()) {
            options.scenario = value;
        } else if (command == "simulate" && flag == "--journal" && options.journal.empty()) {
            options.journal = value;
        } else if (command == "simulate" && flag == "--policy" && !options.policy) {
            if (value != "ecf" && value != "egd") {
                throw UsageError("expected --policy ecf or egd");
            }
            options.policy = value == "ecf" ? Policy::ecf : Policy::egd;
        } else {
            throw UsageError("unsupported or repeated option '" + flag + "'");
        }
    }
    if (options.scenario.empty() || (command == "simulate" && !options.policy)) {
        throw UsageError("missing --scenario or required --policy");
    }
    return options;
}

std::string_view deadline(const Result& task) {
    if (!task.deadline_met) {
        return "pending";
    }
    return *task.deadline_met ? "met" : "missed";
}

Json micros(const auto& value) {
    return value ? Json(value->us()) : Json(nullptr);
}

Json report(const Result& task) {
    return {{"id", task.id},
            {"executor", name(task.decision.executor)},
            {"predicted_input_ready_us", task.decision.input_ready.us()},
            {"predicted_compute_finish_us", task.decision.compute_finish.us()},
            {"predicted_delivery_us", micros(task.decision.delivery)},
            {"input_ready_us", micros(task.input_ready)},
            {"compute_start_us", micros(task.compute_start)},
            {"compute_finish_us", micros(task.compute_finish)},
            {"delivery_us", micros(task.delivery)},
            {"latency_us", micros(task.latency)},
            {"deadline", deadline(task)},
            {"inter_satellite_bytes", task.inter_satellite_bytes},
            {"wasted_bytes", task.wasted_bytes},
            {"computations", task.computations},
            {"interruptions", task.interruptions},
            {"retries", task.retries},
            {"successful_retries", task.successful_retries},
            {"accepted_results", task.accepted_results},
            {"status", name(task.state)}};
}

std::string display(const auto& value) {
    return value ? std::to_string(value->us()) : "-";
}

void print(std::ostream& out, Policy policy, const Result& task) {
    out << name(policy) << " task=" << task.id << " executor=" << name(task.decision.executor)
        << " status=" << name(task.state) << " deadline=" << deadline(task)
        << " accepted_results=" << task.accepted_results
        << "\n  compute_finish_us=" << display(task.compute_finish)
        << " delivery_us=" << display(task.delivery) << " latency_us=" << display(task.latency)
        << "\n  inter_satellite_bytes=" << task.inter_satellite_bytes
        << " wasted_bytes=" << task.wasted_bytes << " interruptions=" << task.interruptions
        << " retries=" << task.retries << " successful_retries=" << task.successful_retries << '\n';
}

void execute(const Options& options, std::ostream& output) {
    std::ifstream input{options.scenario};
    if (!input) {
        throw std::runtime_error("cannot open scenario: " + options.scenario);
    }
    const auto scenario = read_scenario(input);
    std::ofstream journal;
    if (!options.journal.empty()) {
        if (std::filesystem::exists(options.journal) &&
            std::filesystem::equivalent(options.scenario, options.journal)) {
            throw UsageError("journal must differ from scenario");
        }
        journal.open(options.journal, std::ios::binary);
        if (!journal) {
            throw std::runtime_error("cannot open journal: " + options.journal);
        }
    }

    Json runs = Json::array();
    if (!options.json) {
        output << "Synthetic scenario " << scenario.name << " (logical microseconds)\n";
    }
    for (auto policy : {Policy::ecf, Policy::egd}) {
        if (options.policy && *options.policy != policy) {
            continue;
        }
        const auto results = simulate(scenario, policy, journal.is_open() ? &journal : nullptr);
        if (journal.is_open()) {
            journal.close();
            if (!journal) {
                throw std::runtime_error("failed to close journal");
            }
        }
        if (options.json) {
            runs.push_back({{"policy", name(policy)}, {"tasks", Json::array()}});
        }
        for (const auto& result : results) {
            if (options.json) {
                runs.back()["tasks"].push_back(report(result));
            } else {
                print(output, policy, result);
            }
        }
    }
    if (options.json) {
        const Json document{{"scenario", scenario.name},
                            {"synthetic", true},
                            {"horizon_us", scenario.plan.horizon.us()},
                            {"runs", std::move(runs)}};
        output << document.dump() << '\n';
    }
}
} // namespace

int run(std::span<const char* const> arguments, std::ostream& output, std::ostream& error) {
    if (arguments.size() == 1) {
        const std::string_view option{arguments.front()};
        if (option == "--help") {
            output << usage;
            return 0;
        }
        if (option == "--version") {
            output << "orbit " << ORBIT_VERSION << '\n';
            return 0;
        }
    }
    try {
        const std::string_view cmd = arguments.empty() ? "" : arguments.front();
        if (cmd == "trace" || cmd == "workload" || cmd == "experiment" || cmd == "benchmark") {
            orbital_command(arguments, output);
        } else {
            execute(parse(arguments), output);
        }
        return 0;
    } catch (const UsageError& problem) {
        error << "orbit: " << problem.what() << '\n' << usage;
        return 2;
    } catch (const std::exception& problem) {
        error << "orbit: " << problem.what() << '\n';
        return 1;
    }
}
} // namespace orbit::cli
