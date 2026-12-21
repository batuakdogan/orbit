#include "orbit/cli.hpp"
#include "orbit/experiment.hpp"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <array>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace {
using namespace orbit::experiment;
using Json = nlohmann::json;

TEST_CASE("Scenario parsing rejects malformed, ambiguous and unsupported inputs", "[scenario]") {
    std::ifstream file{ORBIT_SCENARIOS "/nominal.json"};
    auto config = Json::parse(file);
    SECTION("malformed syntax") {
        std::istringstream broken{"{"};
        CHECK_THROWS(read_scenario(broken));
        return;
    }
    SECTION("duplicate key") {
        std::istringstream duplicate{R"({"version":1,)" + config.dump().substr(1)};
        CHECK_THROWS(read_scenario(duplicate));
        return;
    }
    SECTION("unsupported version") {
        config["version"] = 2;
    }
    SECTION("capability provenance") {
        config["synthetic"] = false;
    }
    SECTION("missing fields") {
        config.erase("tasks");
    }
    SECTION("floating point time") {
        config["horizon_us"] = 1.5;
    }
    SECTION("unrepresentable time") {
        config["horizon_us"] = 1ULL << 63U;
    }
    SECTION("negative bytes") {
        config["tasks"][0]["input_bytes"] = -1;
    }
    SECTION("zero bitrate") {
        config["contacts"][0]["bitrate_bps"] = 0;
    }
    SECTION("unsupported route") {
        config["contacts"][0]["source"] = "G";
    }
    SECTION("wrong ground station") {
        config["tasks"][0]["destination"] = "H";
    }
    SECTION("unsafe journal identifier") {
        config["tasks"][0]["id"] = "T.2";
    }
    SECTION("unknown field") {
        config["tasks"][0]["expected_us"] = 10;
    }
    std::istringstream input{config.dump()};
    CHECK_THROWS(read_scenario(input));
}

TEST_CASE("Simultaneous link events retain manifest order in the journal", "[journal]") {
    std::ifstream file{ORBIT_SCENARIOS "/nominal.json"};
    auto config = Json::parse(file);
    const auto links = config.at("contacts");
    config["contacts"] = Json::array();
    for (int tick = 10; tick > 0; --tick) {
        for (auto contact : links) {
            contact["start_us"] = tick;
            contact["end_us"] = tick + 1;
            config["contacts"].push_back(contact);
        }
    }
    std::istringstream input{config.dump()};
    std::ostringstream log;
    simulate(read_scenario(input), Policy::egd, &log);
    std::istringstream lines{log.str()};
    std::vector<std::string> openings;
    for (std::string line; std::getline(lines, line);) {
        const auto kind = Json::parse(line).at("kind").get<std::string>();
        if (kind.ends_with(".open")) {
            openings.push_back(kind);
        }
    }
    REQUIRE(openings.size() == 30);
    constexpr std::array order{"link.AB.open", "link.AG.open", "link.BG.open"};
    for (std::size_t i = 0; i < openings.size(); ++i) {
        CHECK(openings[i] == order[i % order.size()]);
    }
}

TEST_CASE("Journal reconstructs the interrupted task and excludes the cancelled arrival",
          "[journal]") {
    std::ifstream file{ORBIT_SCENARIOS "/input-interruption.json"};
    const auto scenario = read_scenario(file);
    std::ostringstream log;
    const auto result = simulate(scenario, Policy::egd, &log).at(0);

    // Only executed events advance the history. Keep repeated entries to detect duplicates.
    std::map<std::string, std::vector<std::int64_t>> history;
    std::vector<std::string> cancelled;
    std::istringstream lines{log.str()};
    for (std::string line; std::getline(lines, line);) {
        const auto record = Json::parse(line);
        const auto kind = record.at("kind").get<std::string>();
        if (record.at("outcome") == "cancelled") {
            cancelled.push_back(kind);
            CHECK(record.at("event_us") == 1'005'004);
            CHECK(record.at("at_us") == 500'000);
        } else {
            REQUIRE(record.at("outcome") == "executed");
            history[kind].push_back(record.at("at_us").get<std::int64_t>());
        }
    }
    REQUIRE(cancelled == std::vector<std::string>{"task.T1.input.arrive.1"});
    CHECK(history.count(cancelled.front()) == 0);
    const auto once = [&](const std::string& kind) {
        const auto& times = history.at(kind);
        REQUIRE(times.size() == 1);
        return Time::from_us(times.front());
    };
    CHECK(once("task.T1.submit") == scenario.tasks[0].submission);
    CHECK(once("task.T1.assign.egd." + std::string{name(result.decision.executor)}) == Time{});
    CHECK(once("task.T1.input.start.1") == Time{});
    CHECK(once("task.T1.input.interrupt.1") == Time::from_us(500'000));
    CHECK(once("link.AB.recover") == Time::from_us(2'500'000));
    CHECK(once("task.T1.input.start.2") == once("link.AB.recover"));
    CHECK(once("task.T1.input.arrive.2") == result.input_ready);
    CHECK(once("task.T1.compute.start") == result.compute_start);
    CHECK(once("task.T1.compute.finish") == result.compute_finish);
    CHECK(once("task.T1.downlink.start.1") == result.compute_finish);
    CHECK(once("task.T1.downlink.accept.1") == result.delivery);
    CHECK(history.at("task.T1.downlink.accept.1").size() == result.accepted_results);
    CHECK(once("task.T1.deadline.met") == scenario.tasks[0].deadline);
    CHECK(result.deadline_met == true);
    CHECK(once("task.T1.final." + std::string{name(result.state)} + ".met") ==
          scenario.plan.horizon);

    std::ostringstream repeat;
    const auto second = simulate(scenario, Policy::egd, &repeat).at(0);
    CHECK(second.delivery == result.delivery);
    CHECK(log.str() == repeat.str());
}

TEST_CASE("CLI JSON includes both independent outcomes including missing delivery", "[cli]") {
    constexpr auto path = ORBIT_SCENARIOS "/downlink-failure.json";
    const auto invoke = [](const auto& args) {
        std::ostringstream output;
        std::ostringstream errors;
        REQUIRE(orbit::cli::run(args, output, errors) == 0);
        REQUIRE(errors.str().empty());
        return output.str();
    };
    const std::array compare{"compare", "--scenario", path, "--json"};
    const auto output = invoke(compare);
    CHECK(output == invoke(compare));
    const auto document = Json::parse(output);
    REQUIRE(document.at("synthetic") == true);
    const auto& runs = document.at("runs");
    REQUIRE(runs.size() == 2);
    CHECK(runs.at(0).at("tasks").at(0).at("delivery_us") == 8'003'003);
    const auto& failed = runs.at(1).at("tasks").at(0);
    CHECK(failed.at("delivery_us").is_null());
    CHECK(failed.at("latency_us").is_null());
    CHECK(failed.at("deadline") == "missed");
    CHECK(failed.at("status") == "waiting_downlink");
    const auto isolated =
        invoke(std::array{"simulate", "--scenario", path, "--policy", "egd", "--json"});
    CHECK(Json::parse(isolated).at("runs").at(0) == runs.at(1));
}

TEST_CASE("Experiment CLI rejects ambiguous usage and reports file failures", "[cli]") {
    constexpr auto path = ORBIT_SCENARIOS "/nominal.json";
    std::ostringstream output;
    std::ostringstream errors;
    const auto status = [&](const auto& args) { return orbit::cli::run(args, output, errors); };
    SECTION("missing policy") {
        CHECK(status(std::array{"simulate", "--scenario", path}) == 2);
    }
    SECTION("unsupported policy") {
        CHECK(status(std::array{"simulate", "--scenario", path, "--policy", "other"}) == 2);
    }
    SECTION("ambiguous journal") {
        CHECK(status(std::array{"compare", "--scenario", path, "--journal", "log"}) == 2);
    }
    SECTION("repeated flag") {
        CHECK(status(std::array{"compare", "--scenario", path, "--json", "--json"}) == 2);
    }
    SECTION("missing file") {
        CHECK(status(std::array{"compare", "--scenario", ORBIT_SCENARIOS "/missing.json"}) == 1);
    }
    CHECK(output.str().empty());
    CHECK(errors.str().starts_with("orbit: "));
}
} // namespace
