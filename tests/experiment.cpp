#include "orbit/experiment.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <fstream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>

namespace {
using namespace orbit::experiment;
constexpr auto us(std::int64_t value) {
    return Time::from_us(value);
}

Scenario fixture(const std::string& file) {
    std::ifstream input{ORBIT_SCENARIOS "/" + file + ".json"};
    REQUIRE(input.good());
    return read_scenario(input);
}

Result single(const Scenario& scenario, Policy policy) {
    const auto results = simulate(scenario, policy);
    REQUIRE(results.size() == 1);
    return results.front();
}

TEST_CASE("Nominal policy comparison matches the independent analytical reference",
          "[experiment]") {
    const auto scenario = fixture("nominal");
    const auto early = single(scenario, Policy::ecf);
    CHECK(early.decision.executor == Satellite::A);
    CHECK(early.compute_finish == us(2'000'000));
    CHECK(early.delivery == us(13'003'003));
    CHECK(early.deadline_met == false);
    CHECK(early.state == State::delivered);
    CHECK(early.inter_satellite_bytes == 0);

    const auto ground = single(scenario, Policy::egd);
    CHECK(ground.decision.executor == Satellite::B);
    CHECK(ground.input_ready == us(1'005'004));
    CHECK(ground.compute_start == ground.input_ready);
    CHECK(ground.compute_finish == us(4'005'004));
    CHECK(ground.delivery == us(6'003'003));
    CHECK(ground.decision.delivery == ground.delivery);
    CHECK(ground.deadline_met == true);
    CHECK(ground.accepted_results == 1);
    CHECK(ground.inter_satellite_bytes - early.inter_satellite_bytes == 1'048'576);
    if (early.delivery && ground.delivery) {
        CHECK((*early.delivery - *ground.delivery).us() == 7'000'000);
    } else {
        FAIL("both reference deliveries are required");
    }
}

TEST_CASE("Future disruptions do not influence the original decision", "[experiment]") {
    SECTION("A whole input is retransmitted and accepted once") {
        const auto scenario = fixture("input-interruption");
        const auto result = single(scenario, Policy::egd);
        CHECK(result.decision.executor == Satellite::B);
        CHECK(result.decision.input_ready == us(1'005'004));
        CHECK(result.decision.compute_finish == us(4'005'004));
        CHECK(result.decision.delivery == us(6'003'003));
        CHECK(result.input_ready == us(3'505'004));
        CHECK(result.compute_start == result.input_ready);
        CHECK(result.compute_finish == us(6'505'004));
        CHECK(result.delivery == us(7'508'007));
        CHECK(result.interruptions == 1);
        CHECK(result.retries == 1);
        CHECK(result.successful_retries == 1);
        CHECK(result.wasted_bytes == 524'288);
        CHECK(result.inter_satellite_bytes == 1'572'864);
        CHECK(result.computations == 1);
        CHECK(result.accepted_results == 1);
        CHECK(result.deadline_met == true);
        CHECK(single(scenario, Policy::ecf).delivery == us(13'003'003));
    }
    SECTION("A lost downlink reverses the nominal ranking") {
        const auto scenario = fixture("downlink-failure");
        const auto early = single(scenario, Policy::ecf);
        CHECK(early.decision.executor == Satellite::A);
        CHECK(early.delivery == us(8'003'003));
        CHECK(early.deadline_met == true);
        const auto result = single(scenario, Policy::egd);
        CHECK(result.decision.executor == Satellite::B);
        CHECK(result.decision.delivery == us(6'003'003));
        CHECK(result.compute_finish == us(4'005'004));
        CHECK(result.delivery == std::nullopt);
        CHECK(result.latency == std::nullopt);
        CHECK(result.interruptions == 1);
        CHECK(result.wasted_bytes == 512);
        CHECK(result.accepted_results == 0);
        CHECK(result.deadline_met == false);
        CHECK(result.state == State::waiting_downlink);
    }
}

// Small intervals in microseconds. One byte per tick, A takes 6 ticks, B takes 3.
Scenario small() {
    return {"small",
            {us(40),
             {{Satellite::A, 1'000'000}, {Satellite::B, 2'000'000}},
             {{{Link::AB, us(0), us(40)}, 8'000'000, 0},
              {{Link::AG, us(0), us(40)}, 8'000'000, 0},
              {{Link::BG, us(0), us(40)}, 8'000'000, 0}}},
            {{"one", us(0), us(10), 2, 1, 6}},
            {}};
}

TEST_CASE("Policy ties and missing or insufficient contacts use deterministic fallbacks",
          "[experiment]") {
    auto scenario = small();
    auto& contacts = scenario.plan.contacts;
    auto& task = scenario.tasks.front();
    auto expected = Satellite::A;
    SECTION("Both prefer the faster remote path") {
        expected = Satellite::B;
    }
    SECTION("Equal finishes with equal deliveries favor A") {
        task.input_bytes = 3;
    }
    SECTION("Equal deliveries favor the earlier compute finish") {
        contacts[1].window.start = us(10);
        contacts[2].window.start = us(10);
        expected = Satellite::B;
    }
    SECTION("A slow remote input makes local execution faster") {
        task.input_bytes = 4;
    }
    SECTION("An absent input link rules out B") {
        contacts.erase(contacts.begin());
    }
    SECTION("An input that overruns close by one tick rules out B") {
        contacts[0].window.end = us(1);
    }
    SECTION("A contact already closed at submission cannot carry the input") {
        contacts[0].window.end = us(2);
        task.submission = us(2);
    }
    SECTION("With no ground contacts EGD falls back to ECF and reports a miss") {
        contacts.resize(1);
        for (auto policy : {Policy::ecf, Policy::egd}) {
            const auto result = single(scenario, policy);
            CHECK(result.decision.executor == Satellite::B);
            CHECK(result.decision.delivery == std::nullopt);
            CHECK(result.delivery == std::nullopt);
            CHECK(result.deadline_met == false);
            CHECK(result.state == State::waiting_downlink);
        }
        return;
    }
    for (auto policy : {Policy::ecf, Policy::egd}) {
        const auto result = single(scenario, policy);
        CHECK(result.decision.executor == expected);
        CHECK(result.compute_start == result.input_ready);
        CHECK(result.delivery == result.decision.delivery);
        CHECK(result.accepted_results == 1);
    }
}

TEST_CASE("Closed contacts, inclusive completion and deadline evaluation are independent",
          "[experiment]") {
    auto scenario = small();
    auto& task = scenario.tasks.front();
    auto& contacts = scenario.plan.contacts;
    SECTION("Completion precedes simultaneous closure, failure, deadline and horizon") {
        contacts[0].window.end = us(2);
        contacts[2].window.end = us(6);
        scenario.outages = {{Link::AB, us(2), us(4)}, {Link::BG, us(6), us(7)}};
        task.deadline = scenario.plan.horizon = us(6);
        const auto result = single(scenario, Policy::egd);
        CHECK(result.delivery == us(6));
        CHECK(result.deadline_met == true);
        CHECK(result.interruptions == 0);
    }
    SECTION("Computation finishes after the last B contact") {
        contacts[2].window.end = us(4);
        CHECK(single(scenario, Policy::ecf).delivery == std::nullopt);
        CHECK(single(scenario, Policy::egd).delivery == us(7));
    }
    SECTION(
        "A too-short first contact is skipped, even with only a fractional tick of propagation") {
        contacts[2].window.end = us(6);
        contacts[2].distance_m = 1;
        contacts.push_back({{Link::BG, us(11), us(13)}, 9'000'000, 1});
        const auto result = single(scenario, Policy::ecf);
        CHECK(result.decision.delivery == us(13));
        CHECK(result.delivery == us(13));
        CHECK(result.deadline_met == false);
        CHECK(single(scenario, Policy::egd).decision.executor == Satellite::A);
    }
    SECTION("Before the deadline unfinished work stays pending") {
        scenario.plan.horizon = us(4);
        const auto result = single(scenario, Policy::egd);
        CHECK(result.deadline_met == std::nullopt);
        CHECK(result.compute_finish == std::nullopt);
        CHECK(result.delivery == std::nullopt);
        CHECK(result.state == State::computing);
    }
    SECTION("Nonintegral work rounds up, latency excludes time before submission") {
        task.submission = us(4);
        task.input_bytes = 1;
        task.work_units = 5;
        const auto result = single(scenario, Policy::ecf);
        CHECK(result.compute_finish == us(8));
        CHECK(result.delivery == us(9));
        CHECK(result.latency == orbit::sim::Duration::from_us(5));
    }
}

TEST_CASE("Committed FIFO reservations predict exclusive CPU and link occupancy", "[experiment]") {
    auto scenario = small();
    scenario.tasks.push_back({"two", us(0), us(30), 2, 1, 6});
    SECTION("Two simultaneous local tasks serialize both computation and a slow downlink") {
        scenario.plan.contacts.erase(scenario.plan.contacts.begin());
        for (auto& task : scenario.tasks) {
            task.output_bytes = 8;
        }
        const auto results = simulate(scenario, Policy::egd);
        CHECK(results[0].compute_finish == us(6));
        CHECK(results[1].compute_start == us(6));
        CHECK(results[1].decision.compute_finish == us(12));
        CHECK(results[0].delivery == us(14));
        CHECK(results[1].decision.delivery == us(22));
        CHECK(results[1].delivery == us(22));
    }
    SECTION("The first remote reservation makes A faster for the second submission") {
        const auto results = simulate(scenario, Policy::ecf);
        CHECK(results[0].decision.executor == Satellite::B);
        CHECK(results[1].decision.executor == Satellite::A);
        CHECK(results[1].compute_start == us(0));
    }
    SECTION("While the input link is occupied the second input waits, then queues for B") {
        scenario.plan.compute_rate_units_per_second[Satellite::A] = 500'000;
        scenario.tasks[1].submission = us(1);
        const auto results = simulate(scenario, Policy::egd);
        CHECK(results[0].compute_finish == us(5));
        CHECK(results[1].decision.input_ready == us(4));
        CHECK(results[1].input_ready == us(4));
        CHECK(results[1].compute_start == us(5));
        CHECK(results[1].compute_finish == us(8));
        CHECK(results[1].delivery == us(9));
    }
}

TEST_CASE("Observable outages, retry limits and propagation losses preserve resource state",
          "[experiment]") {
    auto scenario = small();
    SECTION("An outage active at submission excludes the link") {
        scenario.outages = {{Link::AB, us(0), us(1)}, {Link::AB, us(1), us(2)}};
        scenario.tasks[0].submission = us(1);
        CHECK(single(scenario, Policy::egd).decision.executor == Satellite::A);
    }
    SECTION("Three interrupted attempts exhaust the budget without starting computation") {
        scenario.outages = {
            {Link::AB, us(1), us(2)}, {Link::AB, us(3), us(4)}, {Link::AB, us(5), us(6)}};
        const auto result = single(scenario, Policy::ecf);
        CHECK(result.state == State::failed);
        CHECK(result.retries == 2);
        CHECK(result.successful_retries == 0);
        CHECK(result.interruptions == 3);
        CHECK(result.wasted_bytes == 3);
        CHECK(result.computations == 0);
        CHECK(result.accepted_results == 0);
    }
    SECTION("Failure during propagation wastes exactly one object and allows a full retry") {
        scenario.plan.contacts[2].distance_m = 600;
        scenario.outages = {{Link::BG, us(7), us(8)}};
        const auto result = single(scenario, Policy::ecf);
        CHECK(result.wasted_bytes == 1);
        CHECK(result.delivery == us(12));
        CHECK(result.accepted_results == 1);
        CHECK(result.successful_retries == 1);
        CHECK(result.deadline_met == false);
    }
}

TEST_CASE("Invalid quantities and time overflow fail before an unsafe operation", "[experiment]") {
    auto scenario = small();
    auto& task = scenario.tasks.front();
    auto& input = scenario.plan.contacts.front();
    constexpr auto max = std::numeric_limits<std::int64_t>::max();
    SECTION("zero rate") {
        scenario.plan.compute_rate_units_per_second[Satellite::A] = 0;
    }
    SECTION("negative distance") {
        input.distance_m = -1;
    }
    SECTION("zero bitrate") {
        input.bitrate_bps = 0;
    }
    SECTION("empty interval") {
        input.window.end = input.window.start;
    }
    SECTION("overlapping contacts") {
        scenario.plan.contacts.push_back(input);
    }
    SECTION("empty payload") {
        task.output_bytes = 0;
    }
    SECTION("duplicate id") {
        scenario.tasks.push_back(task);
    }
    SECTION("byte scaling overflow") {
        task.input_bytes = max;
    }
    SECTION("work scaling overflow") {
        task.work_units = max;
    }
    SECTION("absolute time overflow") {
        task.submission = task.deadline = scenario.plan.horizon = us(max);
    }
    CHECK_THROWS(simulate(scenario, Policy::egd));
}

TEST_CASE("Injected changes use completion-first ordering and bounded retransmission", "[fault]") {
    auto s = fixture("nominal");
    SECTION("link retry") {
        s.faults.push_back({FaultKind::link, Link::AB, us(500000), us(1000000)});
        Session run(s, Policy::egd, nullptr, true);
        run.finish();
        const auto r = run.inspect().tasks.front();
        CHECK(std::ranges::any_of(run.audit(0).history, [](const Milestone& m) {
            return m.action == "Input interrupted" && m.at == us(500000) && m.fault == 1;
        }));
        CHECK(r.delivery == us(6008007));
        CHECK(r.interruptions == 1);
        CHECK(r.wasted_bytes == 524288);
        CHECK(r.retransmitted_bytes == 1048576);
        CHECK(r.accepted_results == 1);
    }
    SECTION("exact arrival precedes outage") {
        s.faults.push_back({FaultKind::link, Link::AB, us(1005004), us(3000000)});
        const auto r = single(s, Policy::egd);
        CHECK(r.interruptions == 0);
        CHECK(r.delivery == us(6003003));
    }
    SECTION("rate reduction restarts active input at lower rate") {
        s.faults.push_back({FaultKind::bandwidth, Link::AB, us(500000), us(4000000), 4194304});
        const auto r = single(s, Policy::egd);
        CHECK(r.input_ready == us(2505004));
        CHECK(r.wasted_bytes == 524288);
        CHECK(r.retries == 1);
    }
    SECTION("ground rate reduction and retry") {
        s.faults.push_back({FaultKind::bandwidth, Link::BG, us(5500000), {}, 4096});
        const auto r = single(s, Policy::egd);
        CHECK(r.delivery == us(7503003));
        CHECK(r.wasted_bytes == 512);
        CHECK(r.accepted_results == 1);
    }
    SECTION("permanent loss blocks delivery") {
        s.faults.push_back({FaultKind::satellite, Link::BG, us(5500000), {}});
        const auto r = single(s, Policy::egd);
        CHECK_FALSE(r.delivery);
        CHECK(r.state == State::waiting_downlink);
        CHECK(r.wasted_bytes == 512);
    }
    SECTION("attempt exhaustion") {
        for (int i = 0; i < 3; ++i)
            s.faults.push_back(
                {FaultKind::link, Link::AB, us(100000 + i * 200000), us(200000 + i * 200000)});
        const auto r = single(s, Policy::egd);
        CHECK(r.state == State::failed);
        CHECK(r.retries == 2);
        CHECK_FALSE(r.delivery);
    }
}
TEST_CASE("Portable replacement cannot use stale CPU work or unavailable input", "[fault]") {
    auto s = fixture("nominal");
    SECTION("committed before failure, reassigned at execution loss") {
        for (auto kind : {FaultKind::satellite, FaultKind::cpu}) {
            s.faults = {{kind, Link::BG, us(2000000), us(4500000)}};
            std::ostringstream a, b;
            Session run(s, Policy::egd, &a, true);
            run.advance(us(1999999));
            CHECK(run.inspect().tasks.front().decision.executor == Satellite::B);
            run.finish();
            const auto r = run.inspect().tasks.front();
            REQUIRE(run.audit(0).decisions.size() == 2);
            CHECK(run.audit(0).decisions.front().candidates.size() == 2);
            CHECK(r.assignments == 2);
            CHECK(r.accepted_results == 1);
            CHECK(r.compute_finish == us(4000000));
            CHECK(r.delivery == us(13003003));
            CHECK(r.cancelled_cpu_us.at(Satellite::B) == 994996);
            CHECK(single(s, Policy::egd).delivery == r.delivery);
            simulate(s, Policy::egd, &b);
            CHECK(a.str() == b.str());
        }
    }
    SECTION("source unavailable until restoration") {
        s.faults = {{FaultKind::satellite, Link::AG, us(0), us(2000000)}};
        Session run(s, Policy::egd);
        run.advance(us(1999999));
        CHECK(run.inspect().tasks.front().state == State::submitted);
        run.finish();
        CHECK(run.inspect().tasks.front().delivery.has_value());
    }
    SECTION("no source, no phantom copy") {
        s.faults = {{FaultKind::satellite, Link::AG, us(0), {}}};
        const auto r = single(s, Policy::egd);
        CHECK(r.assignments == 0);
        CHECK_FALSE(r.delivery);
    }
    SECTION("both processors unavailable") {
        s.faults = {{FaultKind::cpu, Link::AG, us(0), {}}, {FaultKind::cpu, Link::BG, us(0), {}}};
        CHECK(single(s, Policy::egd).state == State::submitted);
    }
    SECTION("no fourth assignment") {
        s.faults = {{FaultKind::cpu, Link::BG, us(1200000), us(1500000)},
                    {FaultKind::cpu, Link::AG, us(1600000), us(1800000)},
                    {FaultKind::cpu, Link::BG, us(2800000), {}}};
        const auto r = single(s, Policy::egd);
        CHECK(r.assignments == 3);
        CHECK(r.state == State::failed);
        CHECK_FALSE(r.delivery);
    }
}
} // namespace
