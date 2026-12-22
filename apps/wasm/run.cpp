#include "run.hpp"
#include "orbit/orbital.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace orbit::adapter {
namespace {
using namespace experiment;
using Json = nlohmann::json;
using Clock = std::chrono::steady_clock;

// The parity check opts into exact journal comparison. Ordinary runs have no sink.
class Journal final : public std::streambuf {
  public:
    std::string bytes;

  private:
    std::streamsize xsputn(const char* source, std::streamsize count) override {
        const auto n = static_cast<std::size_t>(count);
        if (n > std::size_t{4} * 1024 * 1024 - bytes.size())
            return 0;
        bytes.append(source, n);
        return count;
    }
};

double milliseconds(Clock::duration elapsed) {
    return std::chrono::duration<double, std::milli>{elapsed}.count();
}

std::string execute(Scenario scenario, Policy policy, bool audit, Clock::time_point start) {
    Journal journal;
    std::ostream stream(&journal);
    const auto parsed = Clock::now();
    Session session{std::move(scenario), policy, audit ? &stream : nullptr};
    if (audit) {
        while (!session.finished())
            session.process(37);
    } else {
        session.finish();
    }
    const auto finished = Clock::now();
    Json tasks = Json::array();
    for (const auto& task : session.inspect().tasks) {
        auto row = task_report(task);
        row["downlink_bytes"] = task.downlink_bytes;
        tasks.push_back(std::move(row));
    }
    Json result{{"tasks", std::move(tasks)}, {"metrics", metrics(session)}};
    if (audit)
        result["journal"] = std::move(journal.bytes);
    auto bytes = result.dump();
    const auto serialized = Clock::now();
    const Json times{{"prepare", milliseconds(parsed - start)},
                     {"execute", milliseconds(finished - parsed)},
                     {"report", milliseconds(serialized - finished)}};
    return R"({"ok":true,"timing_ms":)" + times.dump() + R"(,"result":)" + bytes + "}";
}

std::string error(std::string_view category, std::string_view where, std::string_view message) {
    const Json failure{
        {"category", category}, {"location", where}, {"message", message.substr(0, 512)}};
    return Json{{"ok", false}, {"error", failure}}.dump(-1, ' ', false,
                                                        Json::error_handler_t::replace);
}
} // namespace

std::string run(const Request& request) {
    std::string_view where = "policy";
    try {
        if (!request.generate_only && request.policy != "ecf" && request.policy != "egd")
            return error("policy", where, "expected ecf or egd");
        // With duplicate-key checks enabled, the parser scans the parent on each
        // object close. Bound that work before DOM construction, even for [{}...].
        const auto too_many_objects = [](std::string_view text) {
            return std::ranges::count(text, '{') > 16'384;
        };
        if (too_many_objects(request.input))
            return error("limit", request.configuration ? "trace" : "scenario",
                         "too many opening braces");
        if (request.workload && too_many_objects(*request.workload))
            return error("limit", "workload", "too many opening braces");
        if (request.configuration && too_many_objects(*request.configuration))
            return error("limit", "configuration", "too many opening braces");
        const auto policy = request.policy == "ecf" ? Policy::ecf : Policy::egd;
        const auto start = Clock::now();
        Scenario scenario;
        if (request.configuration) {
            where = "configuration";
            const auto cfg = parse_configuration(*request.configuration);
            if (cfg.count > 2048)
                return error("limit", where, "module supports up to 2048 tasks");
            where = "trace";
            const auto trace = parse_trace(request.input);
            where = request.workload ? "workload" : "configuration";
            scenario = prepare(trace, cfg, request.workload);
            if (request.generate_only)
                return Json{{"ok", true}, {"workload", workload_json(scenario, cfg.seed)}}.dump();
        } else {
            where = "scenario";
            std::istringstream input{std::string{request.input}};
            scenario = read_scenario(input);
            if (scenario.tasks.size() > 2048)
                return error("limit", where, "module supports up to 2048 tasks");
        }
        where = "simulation";
        return execute(std::move(scenario), policy, request.audit, start);
    } catch (const Json::parse_error& e) {
        return error("json", where, e.what());
    } catch (const Json::exception& e) {
        return error("validation", where, e.what());
    } catch (const std::invalid_argument& e) {
        return error("validation", where, e.what());
    } catch (const std::overflow_error& e) {
        return error("overflow", where, e.what());
    } catch (const std::exception& e) {
        return error("execution", where, e.what());
    }
}
} // namespace orbit::adapter
