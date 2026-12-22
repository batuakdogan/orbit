#include "orbit/orbital.hpp"
#include "orbit/cli.hpp"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <array>
#include <fstream>
#include <limits>
#include <sstream>

namespace {
using namespace orbit::experiment;
using Json = nlohmann::json;
constexpr auto trace_file = ORBIT_FIXTURES "/contacts.json";
constexpr auto config_file = ORBIT_FIXTURES "/config.json";
constexpr auto a = static_cast<Satellite>(11);
constexpr auto b = static_cast<Satellite>(22);
constexpr auto c = static_cast<Satellite>(33);
constexpr auto us(std::int64_t value) {
    return Time::from_us(value);
}

std::string read(const char* path) {
    std::ifstream file{path};
    REQUIRE(file.good());
    return {std::istreambuf_iterator<char>(file), {}};
}

Scenario fixture() {
    return prepare(parse_trace(read(trace_file)), parse_configuration(read(config_file)));
}

Json cli(const auto& args) {
    std::ostringstream output, errors;
    const auto status = orbit::cli::run(args, output, errors);
    INFO(errors.str());
    REQUIRE(status == 0);
    return Json::parse(output.str());
}

TEST_CASE("Phase 4-format analytical fixture reproduces nominal decisions in memory and from files",
          "[orbital]") {
    const auto scenario = fixture();
    Session early(scenario, Policy::ecf), ground(scenario, Policy::egd);
    early.finish();
    ground.finish();
    const auto x = early.inspect().tasks.at(0);
    const auto y = ground.inspect().tasks.at(0);
    CHECK(x.decision.executor == a);
    CHECK(x.delivery == us(13'003'003));
    CHECK(y.decision.executor == b);
    CHECK(y.compute_finish == us(4'005'004));
    CHECK(y.delivery == us(6'003'003));
    CHECK(y.decision.delivery == y.delivery);
    const std::array args{"benchmark", "--config", config_file, "--trace", trace_file, "--json"};
    auto report = cli(args);
    CHECK(report.at("trace").at("dataset_verified") == false);
    CHECK(report.at("runs").at("ecf") == metrics(early));
    CHECK(report.at("runs").at("egd") == metrics(ground));
    CHECK(report.at("paired") == paired(early, ground));
    CHECK(report.at("paired").at("matched_egd_minus_ecf_us").at("mean") == -7'000'000);
    auto repeat = cli(args);
    report.erase("performance");
    repeat.erase("performance");
    CHECK(report == repeat);
    const auto single = cli(std::array{"experiment", "--config", config_file, "--trace", trace_file,
                                       "--policy", "egd", "--json"});
    CHECK(single.at("runs").at("egd") == metrics(ground));
}

TEST_CASE("Trace import enforces provenance, geometry, units, samples and integer windows",
          "[orbital]") {
    auto doc = Json::parse(read(trace_file));
    auto& pass = doc["ground"][0];
    auto& pair = doc["inter_satellite"][0];
    SECTION("schema") {
        doc["schema"] = "orbit.contacts.v2";
    }
    SECTION("duplicate key") {
        CHECK_THROWS(parse_trace("{\"schema\":null," + doc.dump().substr(1)));
        return;
    }
    SECTION("checksum") {
        doc["dataset_sha256"] = std::string(64, 'a');
    }
    SECTION("epoch") {
        doc["start_utc"] = "2025-02-29T00:00:00.000000Z";
    }
    SECTION("reference frame") {
        doc["model"]["geometry"] = "TEME";
    }
    SECTION("units") {
        doc["model"]["units"]["range"] = "km";
    }
    SECTION("duplicate node") {
        doc["catalog_ids"][1] = 11;
    }
    SECTION("unknown peer") {
        pair["pair"][1] = 33;
    }
    SECTION("opposite duplicate direction") {
        pair["pair"] = {22, 11};
    }
    SECTION("unknown station") {
        pass["station_id"] = "other";
    }
    SECTION("floating tick") {
        pass["start_us"] = 12e6;
    }
    SECTION("negative tick") {
        pair["start_us"] = -1;
    }
    SECTION("overflow") {
        pass["start_us"] = 1ULL << 63U;
    }
    SECTION("bad duration") {
        pass["duration_us"] = 0;
    }
    SECTION("outside horizon") {
        doc["settings"]["horizon_us"] = 15'000'000;
    }
    SECTION("overlap") {
        auto copy = pair;
        doc["inter_satellite"].push_back(copy);
    }
    SECTION("range") {
        pass["samples"][0]["range_m"] = 0;
    }
    SECTION("range overflow") {
        pass["samples"][0]["range_m"] = std::numeric_limits<std::uint64_t>::max();
    }
    SECTION("range delay mismatch") {
        pass["samples"][0]["delay_us"] = 1;
    }
    SECTION("incomplete grid") {
        doc["settings"]["step_s"] = 2;
    }
    SECTION("missing endpoint") {
        pass["samples"][1]["at_us"] = 17'999'999;
    }
    SECTION("nonfinite number") {
        auto text = doc.dump();
        text.replace(text.find("900000"), 6, "1e999");
        CHECK_THROWS(parse_trace(text));
        return;
    }
    CHECK_THROWS(parse_trace(doc.dump()));
}

TEST_CASE("Contact lookup respects touching windows, start-time range and inclusive arrival",
          "[orbital]") {
    const auto link = pair_link(a, b);
    const ContactIndex index({{{link, us(0), us(10)}, 8'000'000, 0, {{us(0), 600}, {us(10), 100}}},
                              {{link, us(10), us(17)}, 8'000'000, 0, {{us(10), 1}, {us(17), 2}}},
                              {{downlink(a), us(20), us(30)}, 8'000'000, 0}});
    CHECK(index.neighbors(a, us(0)) == std::vector{b});
    CHECK(index.neighbors(b, us(10)) == std::vector{a});
    CHECK(index.neighbors(a, us(20)).empty());
    CHECK(index.range_m(pair_link(b, a), us(5)) == 350);
    CHECK(index.range_m(link, us(10)) == 1);
    CHECK(index.range_m(link, us(11)) == 2);
    CHECK(index.range_m(link, us(17)) == std::nullopt);
    CHECK(index.range_m(downlink(b), us(20)) == std::nullopt);
    const auto down = index.current_or_next(downlink(a), us(0));
    const auto next = index.current_or_next(link, us(10));
    const auto initial = index.next_slot(link, us(0), 1);
    const auto exact = index.next_slot(link, us(5), 3);
    const auto deferred = index.next_slot(link, us(5), 4);
    CHECK((down && down->start == us(20)));
    CHECK((next && next->end == us(17)));
    CHECK((initial && initial->arrival == us(4)));
    CHECK((exact && exact->arrival == us(10)));
    CHECK((deferred && deferred->start == us(10)));
    CHECK(index.next_slot(link, us(5), 7) == std::nullopt);
    CHECK(index.next_slot(link, us(17), 1) == std::nullopt);
    CHECK_THROWS(index.next_slot(link, us(0), std::numeric_limits<std::int64_t>::max()));
    const Contact reverse{{Link{b, a}, us(0), us(10)}, 8'000'000, 0};
    CHECK_THROWS_AS(ContactIndex({reverse}), std::invalid_argument);
}

TEST_CASE("Each interrupted leg counts partial bytes once and invalidates its old arrival",
          "[orbital]") {
    auto s = fixture();
    // The engine skips cancelled ticks. An unrelated outage on a pair without
    // geometry supplies live observation ticks at both obsolete arrivals.
    s.plan.compute_rate_units_per_second[c] = 2;
    s.outages = {{pair_link(a, b), us(500'000), us(750'000)},
                 {pair_link(a, c), us(1'005'004), us(6'003'003)},
                 {downlink(b), us(5'500'000), us(6'000'000)}};
    Session session(s, Policy::egd);
    session.advance(us(750'000));
    CHECK(session.inspect().disrupted.empty());
    session.advance(us(1'005'004));
    REQUIRE(session.now() == us(1'005'004));
    CHECK(session.inspect().disrupted == std::vector{pair_link(a, c)});
    const auto retry = session.inspect().tasks.at(0);
    CHECK(retry.input_ready == std::nullopt);
    CHECK(retry.inter_satellite_bytes == 524'288 + 267'391);
    session.advance(us(6'003'003));
    REQUIRE(session.now() == us(6'003'003));
    CHECK(session.inspect().disrupted.empty());
    const auto partial = metrics(session);
    CHECK(partial.at("delivered") == 0);
    CHECK(partial.at("inter_satellite_bytes") == 1'572'864);
    CHECK(partial.at("downlink_bytes") == 515);
    CHECK(partial.at("wasted_bytes") == 524'800);
    session.finish();
    const auto completed = session.inspect().tasks.at(0);
    CHECK(completed.delivery == us(7'003'003));
    CHECK(completed.accepted_results == 1);
    CHECK(completed.successful_retries == 2);
    CHECK(completed.retries == 2);
    CHECK(completed.interruptions == 2);
    CHECK(completed.downlink_bytes == 1'536);
    CHECK(completed.wasted_bytes == 524'800);
}

TEST_CASE("A policy-only delivery counts toward success and stays out of paired latency",
          "[orbital]") {
    auto s = fixture();
    std::erase_if(s.plan.contacts,
                  [](const Contact& link) { return link.window.link == downlink(a); });
    Session x(s, Policy::ecf), y(s, Policy::egd);
    x.finish();
    y.finish();
    const auto comparison = paired(x, y);
    CHECK(comparison.at("only_egd") == 1);
    CHECK(comparison.at("both") == 0);
    CHECK(comparison.at("on_time_only_egd") == 1);
    CHECK(comparison.at("matched_egd_minus_ecf_us").at("mean").is_null());
    CHECK(metrics(x).at("deadline_success") == 0.0);
    CHECK(metrics(y).at("deadline_success") == 1.0);
}

TEST_CASE("Multiple executor ties, unseen submissions and hidden outages use a common snapshot",
          "[orbital]") {
    auto s = fixture();
    s.plan.compute_rate_units_per_second[c] = 2;
    for (auto contact : fixture().plan.contacts) {
        if (contact.window.link == downlink(a))
            continue;
        contact.window.link = contact.window.link.second ? pair_link(a, c) : downlink(c);
        s.plan.contacts.push_back(contact);
    }
    CHECK(simulate(s, Policy::egd).front().decision.executor == b);
    s.plan.compute_rate_units_per_second[c] = 3;
    CHECK(simulate(s, Policy::ecf).front().decision.executor == a);
    const auto first = simulate(s, Policy::egd).front();
    CHECK(first.decision.executor == c);
    s.tasks.push_back({"other", us(1), us(1000), 1, 1, 1, c});
    s.outages.push_back({downlink(c), us(5'500'000), us(10'000'000)});
    Session session(s, Policy::egd);
    session.advance(us(0));
    auto snapshot = session.inspect();
    REQUIRE(snapshot.tasks.size() == 1);
    CHECK(snapshot.tasks[0].decision.executor == first.decision.executor);
    CHECK(snapshot.tasks[0].decision.delivery == first.decision.delivery);
    REQUIRE(snapshot.transfers.size() == 1);
    CHECK(snapshot.transfers[0].from == a);
    CHECK(snapshot.transfers[0].to == c);
    CHECK(snapshot.transfers[0].slot.arrival == us(1'005'004));
    CHECK(snapshot.processors.at(c) == std::vector<std::string>{"T1"});
    session.finish();
    const auto interrupted = session.inspect().tasks.at(0);
    CHECK(interrupted.delivery == std::nullopt);
    CHECK(interrupted.interruptions == 1);
    CHECK(interrupted.downlink_bytes == 512);
}

TEST_CASE("Opposite-direction reservations share a single pair FIFO through arrival", "[orbital]") {
    auto s = fixture();
    // The first task wants B's earlier pass. The second originates on B and
    // can only use A's later pass because its output cannot fit B's pass.
    s.tasks.push_back({"reverse", us(0), us(20'000'000), 1'048'576, 5'120, 1, b});
    Session session(s, Policy::egd);
    session.finish();
    const auto tasks = session.inspect().tasks;
    CHECK(tasks[0].decision.executor == b);
    CHECK(tasks[1].decision.executor == a);
    CHECK(tasks[1].decision.input_ready == us(2'010'008));
    CHECK(tasks[1].input_ready == tasks[1].decision.input_ready);
    CHECK(tasks[1].delivery == us(17'003'003));
}

TEST_CASE("Clock stepping, budgets, read-only inspection and separate instances preserve journals",
          "[orbital]") {
    auto s = fixture();
    s.tasks.push_back({"two", us(0), us(20'000'000), 1'048'576, 1024, 6, a});
    std::ostringstream log1, log2;
    Session one(s, Policy::egd, &log1), two(s, Policy::egd, &log2);
    CHECK(one.process(0).executed == 0);
    one.advance(us(2'000'000));
    CHECK(two.now() == us(0));
    CHECK(two.inspect().tasks.empty());
    auto before = metrics(one);
    CHECK(metrics(one) == before);
    CHECK(before.at("submitted") == 2);
    two.finish();
    while (!one.finished())
        REQUIRE(one.process(2).executed <= 2);
    CHECK(log1.str() == log2.str());
    CHECK(metrics(one) == metrics(two));
    CHECK(one.inspect().tasks[1].compute_start == one.inspect().tasks[0].compute_finish);
    CHECK(one.inspect().tasks[1].delivery == one.inspect().tasks[1].decision.delivery);
    CHECK(metrics(one).at("cpu_wait_us").at("p95") == 1'994'996);
    one.finish();
    CHECK(metrics(one) == metrics(two));
}

TEST_CASE("Seeded workload streams are independent of hardware and bitrate and enforce a drain",
          "[orbital]") {
    const auto trace = parse_trace(read(trace_file));
    auto cfg = parse_configuration(read(config_file));
    cfg.count = 50;
    cfg.cutoff = us(10'000'000);
    cfg.sources.clear();
    cfg.profiles[0].input_bytes = {1, 999};
    const auto reference = prepare(trace, cfg);
    CHECK(reference.tasks == prepare(trace, cfg).tasks);
    cfg.rates = {8};
    cfg.pair_bps = 10;
    CHECK(reference.tasks == prepare(trace, cfg).tasks);
    cfg.seed = 7;
    CHECK(reference.tasks != prepare(trace, cfg).tasks);
    cfg.cutoff = us(10'000'001);
    CHECK_THROWS(prepare(trace, cfg));
    cfg.cutoff = us(10'000'000);
    cfg.sources = {c};
    CHECK_THROWS(prepare(trace, cfg));
    auto doc = Json::parse(read(config_file));
    doc["communication"]["max_tx"] = 2;
    CHECK_THROWS(parse_configuration(doc.dump()));
}

TEST_CASE("Replay uses the supplied tasks and enforces the workload contract", "[orbital]") {
    const auto trace = parse_trace(read(trace_file));
    auto cfg = parse_configuration(read(config_file));
    cfg.seed = std::numeric_limits<std::uint64_t>::max();
    cfg.count = 2;
    const auto original = prepare(trace, cfg);
    const auto bytes = workload_json(original, cfg.seed);
    CHECK(prepare(trace, cfg, bytes).tasks == original.tasks);
    auto input = Json::parse(bytes);
    auto& row = input["tasks"][0];
    row["id"] = "replacement";
    CHECK(prepare(trace, cfg, input.dump()).tasks.front().id == "replacement");
    SECTION("duplicate") {
        row["id"] = input["tasks"][1]["id"];
    }
    SECTION("source") {
        row["source"] = 4'294'967'307ULL;
    }
    SECTION("size") {
        row["input_bytes"] = 0;
    }
    SECTION("timing") {
        row["deadline_us"] = 1;
    }
    SECTION("profile") {
        row["profile"] = "unknown";
    }
    SECTION("count") {
        input["tasks"].erase(1);
    }
    SECTION("seed") {
        input["seed"] = 1;
    }
    CHECK_THROWS(prepare(trace, cfg, input.dump()));
}

TEST_CASE("Latency excludes censored tasks and paired categories partition all submissions",
          "[orbital]") {
    auto s = fixture();
    s.plan.contacts = {{{downlink(a), us(0), us(22)}, 8'000'000, 0}};
    s.plan.compute_rate_units_per_second[a] = 1'000'000;
    s.plan.horizon = us(22);
    s.tasks.clear();
    for (int i = 0; i < 22; ++i)
        s.tasks.push_back({std::to_string(i), us(0), us(2), 1, 1, 1, a});
    Session x(s, Policy::ecf), y(s, Policy::egd);
    x.finish();
    y.finish();
    auto r = metrics(x);
    CHECK(r.at("submitted") == 22);
    CHECK(r.at("computed") == 22);
    CHECK(r.at("on_time") == 1);
    CHECK(r.at("late") == 20);
    CHECK(r.at("undelivered") == 1);
    CHECK(r.at("latency_us").at("median") == 12);
    CHECK(r.at("latency_us").at("p95") == 21);
    CHECK(r.at("latency_us").at("p99") == 22);
    CHECK(r.at("processors").at("11").at("utilization") == 1.0);
    CHECK(r.at("downlink_bytes") == 21);
    const auto comparison = paired(x, y);
    CHECK(comparison.at("both") == 21);
    CHECK(comparison.at("neither") == 1);
    CHECK(comparison.at("equal") == 21);
    s.plan.contacts.clear();
    Session empty(s, Policy::egd);
    empty.finish();
    CHECK(metrics(empty).at("latency_us").at("mean").is_null());
    CHECK_THROWS(paired(x, empty));
}

TEST_CASE("Cursor observations account for idle intervals without advancing the event clock",
          "[orbital]") {
    Session session(fixture(), Policy::egd);
    REQUIRE(session.advance(us(500'000), 1).reason == orbit::sim::StopReason::budget);
    CHECK(session.cursor() == us(0));
    session.advance(us(500'000));
    CHECK(session.now() == us(0));
    CHECK(session.cursor() == us(500'000));
    CHECK(session.inspect().tasks.at(0).inter_satellite_bytes == 0);
    CHECK(metrics(session, Observation::cursor).at("inter_satellite_bytes") == 524'288);
    session.advance(us(1'001'000));
    auto view = session.inspect(Observation::cursor);
    CHECK(view.tasks.at(0).inter_satellite_bytes == 1'048'576);
    REQUIRE(view.transfers.size() == 1);
    session.advance(us(1'005'004));
    CHECK(session.inspect(Observation::cursor).transfers.empty());
    session.finish();
    CHECK(metrics(session) == metrics(session, Observation::cursor));
}
} // namespace
