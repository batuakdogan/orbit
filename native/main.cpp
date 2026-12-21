#include "recovery.hpp"

#include <charconv>
#include <fcntl.h>
#include <filesystem>
#include <iostream>
#include <map>
#include <nlohmann/json.hpp>
#include <string_view>
#include <system_error>
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

namespace {
using namespace orbit::native;
namespace fs = std::filesystem;
volatile std::sig_atomic_t interrupted = 0;
extern "C" void cancel(int signal_number) {
    interrupted = signal_number;
}

constexpr std::string_view usage =
    "Usage: orbit-native demo --scenario local|offload|interruption|worker-exit\n"
    "       or --scenario "
    "crash-recovery|planned-outage|worker-restart|stale-result|duplicate-result|retry-exhaustion\n"
    "       [--attempts N] [--restarts N] [--backoff-ms N] [--max-backoff-ms N] [--multiplier N]\n"
    "       [--heartbeat-ms N] [--suspect-ms N] [--timeout-ms N] [--deadline-ms N]\n"
    "       [--restart-ms N] [--startup-ms N] [--shutdown-ms N]\n"
    "       [--json] [--journal NEW_FILE] [--chunk BYTES] [--queue-bytes N] [--max-payload N]\n"
    "       [--input-rate BYTES_PER_SECOND] [--ground-rate BYTES_PER_SECOND]\n"
    "       [--input-open-ms N] [--ground-open-ms N] [--close-ms N --reopen-ms N]\n";

std::string worker_path() {
#ifdef __APPLE__
    std::uint32_t length = 0;
    _NSGetExecutablePath(nullptr, &length);
    std::vector<char> path(length);
    if (_NSGetExecutablePath(path.data(), &length) != 0)
        throw std::runtime_error("cannot resolve executable");
    const auto exe = fs::canonical(path.data());
#else
    const auto exe = fs::canonical("/proc/self/exe");
#endif
    return (exe.parent_path() / "orbit-worker").string();
}

struct Options {
    Config config;
    std::optional<Plan> recovery{};
    bool json{};
    std::string journal{};
};

Options parse(std::span<char*> args) {
    if (args.empty() || std::string_view{args.front()} != "demo")
        throw std::invalid_argument("expected demo");
    std::map<std::string, std::string> flags;
    for (std::size_t i = 1; i < args.size(); ++i) {
        const std::string key = args[i];
        if (!key.starts_with("--") || flags.contains(key))
            throw std::invalid_argument("bad or repeated option " + key);
        if (key == "--json") {
            flags[key] = "true";
            continue;
        }
        ++i;
        if (i == args.size() || !*args[i] || std::string_view{args[i]}.starts_with("--"))
            throw std::invalid_argument("missing value for " + key);
        flags[key] = args[i];
    }
    const std::map<std::string, Demo> scenarios{{"local", Demo::local},
                                                {"offload", Demo::offload},
                                                {"interruption", Demo::interruption},
                                                {"worker-exit", Demo::worker_exit}};
    const auto it = scenarios.find(flags["--scenario"]);
    Options options{defaults(Demo::local)};
    if (it != scenarios.end())
        options.config = defaults(it->second);
    else {
        for (auto scenario : {Scenario::crash, Scenario::outage, Scenario::restart, Scenario::stale,
                              Scenario::duplicate, Scenario::exhaustion})
            if (flags["--scenario"] == scenario_name(scenario))
                options.recovery = recovery_defaults(scenario);
        if (!options.recovery)
            throw std::invalid_argument("missing or unknown scenario");
    }
    flags.erase("--scenario");
    options.json = flags.erase("--json") != 0;
    if (auto node = flags.extract("--journal"); !node.empty())
        options.journal = node.mapped();
    const auto number = [&flags](const char* key, auto& field, std::uint32_t scale = 1) {
        const auto entry = flags.extract(key);
        if (entry.empty())
            return;
        const auto& s = entry.mapped();
        std::uint32_t v{};
        const auto end = s.data() + s.size();
        const auto [ptr, ec] = std::from_chars(s.data(), end, v);
        if (ptr != end || ec != std::errc{} || v > UINT32_MAX / scale)
            throw std::invalid_argument(std::string{"invalid value for "} + key);
        field = v * scale;
    };
    if (options.recovery) {
        auto& p = options.recovery->policy;
        number("--attempts", p.attempts);
        number("--restarts", p.restarts);
        number("--backoff-ms", p.backoff_ms);
        number("--max-backoff-ms", p.max_backoff_ms);
        number("--multiplier", p.multiplier);
        number("--restart-ms", p.restart_ms);
        number("--heartbeat-ms", p.heartbeat_ms);
        number("--suspect-ms", p.suspect_ms);
        number("--timeout-ms", p.timeout_ms);
        number("--deadline-ms", p.deadline_ms);
        number("--startup-ms", p.startup_ms);
        number("--shutdown-ms", p.shutdown_ms);
    }
    auto& c = options.recovery ? options.recovery->transfer : options.config;
    number("--chunk", c.chunk);
    number("--queue-bytes", c.queue_bytes);
    number("--max-payload", c.max_payload);
    number("--input-rate", c.input.bytes_s);
    number("--ground-rate", c.ground.bytes_s);
    number("--input-open-ms", c.input.open_us, 1000);
    number("--ground-open-ms", c.ground.open_us, 1000);
    if (c.input.gap) {
        number("--close-ms", c.input.gap->close_us, 1000);
        number("--reopen-ms", c.input.gap->reopen_us, 1000);
    }
    if (!flags.empty())
        throw std::invalid_argument("unsupported option " + flags.begin()->first);
    if (options.recovery)
        validate(*options.recovery);
    else
        validate(c);
    return options;
}

void display(const nlohmann::json& r) {
    const auto& input = r.at("input_transfer");
    const auto& ground = r.at("ground_transfer");
    std::cout << r.at("scenario") << " SAT-A pid=" << r.at("pids").at("SAT-A")
              << " SAT-B pid=" << r.at("pids").at("SAT-B") << " executor=" << r.at("executor")
              << "\ninput_bytes=" << r.at("input_bytes") << " pair_bytes=" << input.at("bytes")
              << " ground_bytes=" << ground.at("bytes") << " verified=" << r.at("verified")
              << " accepted=" << r.at("accepted") << "\nstartup_us=" << r.at("startup_us")
              << " input_us=" << input.at("duration_us") << " compute_ns=" << r.at("compute_ns")
              << " ground_us=" << ground.at("duration_us")
              << " end_to_end_us=" << r.at("end_to_end_us")
              << "\ninput_wait_us=" << input.at("contact_wait_us")
              << " ground_wait_us=" << ground.at("contact_wait_us")
              << " interruptions=" << input.at("interruptions");
    if (input.at("interruptions") != 0)
        std::cout << " bytes_before/during/after=" << input.at("before_gap_bytes") << "/"
                  << input.at("during_gap_bytes") << "/" << input.at("after_gap_bytes");
    std::cout << "\noutcome=" << r.at("outcome") << " shutdown=" << r.at("shutdown") << '\n';
}
} // namespace

int main(int argc, char** argv) {
    if (argc == 2 && std::string_view{argv[1]} == "--help") {
        std::cout << usage;
        return 0;
    }
    try {
        Options options{defaults(Demo::local)};
        try {
            options = parse(std::span{argv + 1, static_cast<std::size_t>(argc - 1)});
        } catch (const std::invalid_argument& e) {
            std::cerr << e.what() << '\n' << usage;
            return 2;
        }
        struct sigaction action{};
        sigemptyset(&action.sa_mask);
        // An inherited SIG_IGN for SIGCHLD can auto-reap workers before waitpid.
        action.sa_handler = SIG_DFL;
        if (sigaction(SIGCHLD, &action, nullptr) < 0)
            throw std::system_error(errno, std::generic_category(), "enable worker exit status");
        action.sa_handler = cancel;
        if (sigaction(SIGINT, &action, nullptr) < 0 || sigaction(SIGTERM, &action, nullptr) < 0)
            throw std::system_error(errno, std::generic_category(), "install interrupt handler");
        std::optional<Fd> file;
        Journal journal;
        if (!options.journal.empty()) {
            const int fd =
                ::open(options.journal.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
            if (fd < 0)
                throw std::system_error(errno, std::generic_category(), "create new journal");
            file.emplace(fd);
            journal = [fd](std::string_view line) {
                while (!line.empty()) {
                    const auto n = ::write(fd, line.data(), line.size());
                    if (n > 0)
                        line.remove_prefix(static_cast<std::size_t>(n));
                    else if (n == 0 || errno != EINTR)
                        throw std::runtime_error("journal write failed");
                }
            };
        }
        const auto path = worker_path();
        if (options.recovery) {
            const auto r = recover(*options.recovery, path, journal, &interrupted);
            if (options.json)
                std::cout << r.dump() << '\n';
            else {
                for (const auto& session : r.at("sessions"))
                    std::cout << session.at("worker")
                              << " incarnation=" << session.at("incarnation")
                              << " pid=" << session.at("pid") << '\n';
                for (const auto& step : r.at("attempt_history"))
                    std::cout << "attempt " << step.at("attempt") << " assigned "
                              << step.at("worker")
                              << " input_bytes=" << step.at("input").at("bytes")
                              << " compute_ns=" << step.at("compute_ns")
                              << " ground_bytes=" << step.at("ground").at("bytes")
                              << " outcome=" << step.at("outcome") << '\n';
                for (const auto& failure : r.at("failure_history"))
                    std::cout << "detected " << failure << '\n';
                std::cout << "state=" << r.at("state") << " outcome=" << r.at("outcome")
                          << " accepted=" << r.at("accepted") << " verified=" << r.at("verified")
                          << " retransmitted=" << r.at("retransmitted_input_bytes")
                          << " stale=" << r.at("stale_rejected")
                          << " duplicate=" << r.at("duplicates_rejected")
                          << " reaped=" << r.at("reaped") << '\n';
            }
            return r.at("verified") == true ? 0 : 4;
        }
        const auto report = run(options.config, {path, path}, journal, &interrupted);
        if (options.json)
            std::cout << report.dump() << '\n';
        else
            display(report);
        return report.at("outcome") == "worker_exit_detected" ? 3 : 0;
    } catch (const std::exception& e) {
        std::cerr << "orbit-native: " << e.what() << '\n';
        return interrupted ? 128 + interrupted : 1;
    }
}
