#include "recovery.hpp"
#include "child.hpp"
#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cerrno>
#include <climits>
#include <nlohmann/json.hpp>
#include <sys/wait.h>
#include <unistd.h>

namespace {
using namespace orbit::native;
using Json = nlohmann::json;

void processing(Task& task) {
    task.transition(State::input);
    task.received = input_size;
    task.transition(State::ready);
    task.transition(State::computing);
    task.transition(State::pending);
    task.transition(State::output);
    task.delivered = output_size;
}

TEST_CASE("Recovery ownership requires a live attempt and all verified pixels", "[recovery-unit]") {
    const auto original = tile();
    const auto expected = downsample(original, side, side);
    Task task{{}, Deadline{} + 10s};
    CHECK_THROWS_AS(task.assign(Id::b, 1, Deadline{}), std::logic_error);
    task.input_available = true;
    task.assign(Id::b, 1, Deadline{});
    const auto old = task.owner;
    CHECK_THROWS_AS(task.transition(State::computing), std::logic_error);
    task.transition(State::input);
    task.received = input_size - 1;
    CHECK_THROWS_AS(task.transition(State::ready), std::logic_error);
    task.invalidate("worker_exited");
    CHECK(task.submit(old, original, expected, Deadline{}) == Verdict::stale);
    task.transition(State::retrying);
    CHECK_THROWS_AS(task.assign(Id::b, 1, Deadline{}), std::logic_error);
    task.assign(Id::b, 2, Deadline{} + 1s);
    REQUIRE(task.owner.attempt == 2);
    processing(task);
    for (auto invalid :
         {old, Owner{Id::c, 2, 2}, Owner{Id::b, 1, 2}, Owner{Id::b, 2, 1}, Owner{Id::b, 2, 2, 2}}) {
        CHECK(task.submit(invalid, original, expected, Deadline{} + 2s) == Verdict::stale);
    }
    auto wrong = expected;
    wrong.back() ^= 1U;
    CHECK(task.submit(task.owner, original, wrong, Deadline{} + 2s) == Verdict::invalid);
    wrong.pop_back();
    CHECK(task.submit(task.owner, original, wrong, Deadline{} + 2s) == Verdict::invalid);
    CHECK_THROWS_AS(task.submit(task.owner, original, expected, task.deadline), Timeout);
    REQUIRE(task.state == State::output);
    SECTION("commit is irreversible") {
        REQUIRE(task.submit(task.owner, original, expected, Deadline{} + 2s) == Verdict::accepted);
        CHECK(task.submit(task.owner, original, expected, Deadline{} + 3s) == Verdict::duplicate);
        CHECK(task.submit(old, original, expected, Deadline{} + 3s) == Verdict::stale);
        CHECK_THROWS_AS(task.invalidate("too_late"), std::logic_error);
        CHECK_THROWS_AS(task.transition(State::retrying), std::logic_error);
        CHECK(task.state == State::delivered);
    }
    SECTION("terminal failure") {
        task.transition(State::failed);
        CHECK(task.submit(task.owner, original, expected, Deadline{} + 3s) == Verdict::stale);
    }
    SECTION("cancelled") {
        task.transition(State::cancelled);
        CHECK(task.submit(task.owner, original, expected, Deadline{} + 3s) == Verdict::stale);
    }
}

TEST_CASE("Attempt limits, capped backoff and health checks use bounded monotonic deadlines",
          "[recovery-unit]") {
    Policy p;
    CHECK(delay_ms(p, 1) == 100);
    CHECK(delay_ms(p, 3) == 400);
    CHECK(delay_ms(p, 6) == 1000);
    p.multiplier = UINT_MAX;
    CHECK(delay_ms(p, 2) == 1000);
    CHECK_THROWS_AS(next_id(255), std::overflow_error);
    CHECK(health(p, 1499ms) == Health::healthy);
    CHECK(health(p, 1500ms) == Health::suspected);
    CHECK(health(p, 3000ms) == Health::expired);
    CHECK(health(p, 1ms) == Health::healthy);
    auto plan = recovery_defaults(Scenario::crash);
    plan.policy.attempts = 9;
    CHECK_THROWS_AS(validate(plan), std::invalid_argument);
    Task task{{}, Deadline{} + 10s};
    task.input_available = true;
    for (std::uint8_t i = 1; i <= 3; ++i) {
        task.assign(Id::b, i, Deadline{});
        task.invalidate("worker_exited");
        if (i < 3)
            task.transition(State::retrying);
    }
    CHECK(std::string{task.retry_blocker(Deadline{})} == "retry_budget_exhausted");
    task.transition(State::retrying);
    CHECK_THROWS_AS(task.assign(Id::c, 1, Deadline{}), std::logic_error);
}

TEST_CASE("Session frames reject obsolete registrations and wrong attempt data",
          "[recovery-unit]") {
    const auto hello = encode(Id::b, {Type::hello, 0, 1}, {1, 1});
    CHECK_THROWS_AS(decode(Id::b, hello, {2, 1}), std::invalid_argument);
    const auto frame = encode(Id::c, {Type::result, 0, 0, 64}, {2, 3});
    CHECK(decode(Id::c, frame, {2, 3}).length == 64);
    CHECK_THROWS_AS(decode(Id::c, frame, {2, 4}), std::invalid_argument);
    CHECK_THROWS_AS(decode(Id::c, frame, {1, 3}), std::invalid_argument);
    CHECK_THROWS_AS(decode(Id::b, frame, {2, 3}), std::invalid_argument);
    CHECK_THROWS_AS(decode(Id::c, frame), std::invalid_argument);
}

struct Log {
    std::vector<Json> rows;
    void append(std::string_view line) {
        rows.push_back(Json::parse(line));
    }
    std::size_t index(std::string_view kind) const {
        const auto it = std::find_if(rows.begin(), rows.end(),
                                     [kind](const auto& row) { return row.at("event") == kind; });
        REQUIRE(it != rows.end());
        return static_cast<std::size_t>(it - rows.begin());
    }
    void clean() const {
        unsigned count = 0;
        for (const auto& row : rows)
            if (row.at("event") == "worker.spawned") {
                int status{};
                const auto pid = row.at("pid").get<pid_t>();
                REQUIRE(pid > 0);
                const auto result = waitpid(pid, &status, WNOHANG);
                const auto error = errno;
                REQUIRE(result == -1);
                REQUIRE(error == ECHILD);
                ++count;
            }
        REQUIRE(count >= 2);
    }
    Json run(Plan plan) {
        const auto r =
            recover(plan, ORBIT_WORKER_PATH, [this](std::string_view line) { append(line); });
        clean();
        REQUIRE(r.at("cleanup") == true);
        REQUIRE(r.at("reaped") == r.at("spawned"));
        REQUIRE(r.at("attempts") == r.at("attempt_history").size());
        return r;
    }
};
Plan quick(Scenario scenario) {
    auto plan = recovery_defaults(scenario);
    if (scenario != Scenario::outage)
        plan.transfer.input.bytes_s = 32'000'000;
    plan.policy.backoff_ms = 15;
    plan.policy.restart_ms = 15;
    return plan;
}

TEST_CASE("Crash checkpoint precedes revocation, full retransmission and unique acceptance",
          "[recovery-process]") {
    Log log;
    const auto r = log.run(quick(Scenario::crash));
    REQUIRE(r.at("accepted") == 1);
    CHECK(r.at("retransmitted_input_bytes") == input_size);
    CHECK(r.at("wasted_bytes") == input_size);
    CHECK(r.at("worker_failures") == 1);
    CHECK(r.at("reassignments") == 1);
    CHECK(r.at("restarts") == 0);
    CHECK(r.at("attempt_history").at(0).at("worker") == "SAT-B");
    CHECK(r.at("attempt_history").at(1).at("worker") == "SAT-C");
    CHECK(r.at("failure_history").at(0).at("detection_us").is_number());
    CHECK(r.at("recovery_us").is_number());
    const std::array order{"input.reconstructed", "compute.checkpoint",       "fault.injected",
                           "failure.detected",    "attempt.invalidated",      "retry.scheduled",
                           "task.reassigned",     "retransmission.completed", "compute.completed",
                           "result.accepted"};
    for (std::size_t i = 1; i < order.size(); ++i)
        CHECK(log.index(order.at(i - 1)) < log.index(order.at(i)));
}

TEST_CASE("Partial data never survives the failed executor or replaces authoritative input",
          "[recovery-process]") {
    for (auto fault : {Fault::input, Fault::ready, Fault::pending, Fault::output, Fault::source}) {
        auto plan = quick(Scenario::crash);
        plan.fault = fault;
        Log log;
        const auto r = log.run(plan);
        if (fault == Fault::source) {
            CHECK(r.at("accepted") == 0);
            CHECK(r.at("outcome") == "source_unavailable");
            CHECK(r.at("attempts") == 1);
        } else {
            REQUIRE(r.at("accepted") == 1);
            CHECK(r.at("attempts") == 2);
            CHECK(r.at("retransmitted_input_bytes") == input_size);
            const auto lost = fault == Fault::input
                                  ? plan.transfer.chunk
                                  : input_size + (fault == Fault::output ? plan.transfer.chunk : 0);
            CHECK(r.at("wasted_bytes") == lost);
        }
    }
}

TEST_CASE("Local health probes distinguish a closed contact from termination during that gap",
          "[recovery-process]") {
    auto plan = quick(Scenario::outage);
    // A heartbeat cannot be inserted into an in-flight frame. Allow for
    // instrumented startup, then center the same 800 ms gap's leading edge
    // between the second and third credits (968.75 ms and 1031.25 ms).
    plan.transfer.chunk = 65'536;
    plan.transfer.input.open_us = 843'750;
    plan.transfer.input.gap = Gap{1'000'000, 1'800'000};
    Log log;
    SECTION("live owner") {
        const auto r = log.run(plan);
        REQUIRE(r.at("accepted") == 1);
        CHECK(r.at("restarts") == 0);
        CHECK(r.at("reassignments") == 0);
        CHECK(r.at("suspicions") == 0);
        const auto& input = r.at("attempt_history").at(0).at("input");
        CHECK(input.at("before_gap_bytes") > 0);
        CHECK(input.at("during_gap_bytes") == 0);
        CHECK(input.at("after_gap_bytes") > 0);
        const auto start = log.index("transfer.paused"), end = log.index("transfer.resumed");
        unsigned probes = 0;
        for (auto i = start; i < end; ++i) {
            const auto& row = log.rows.at(i);
            CHECK(row.at("event") != "transfer.forwarded");
            if (row.at("event") == "worker.heartbeat" && row.at("worker") == "SAT-B")
                ++probes;
        }
        CHECK(probes > 0);
    }
    SECTION("worker exit") {
        plan.fault = Fault::outage;
        const auto r = log.run(plan);
        CHECK(r.at("accepted") == 1);
        CHECK(r.at("attempts") == 2);
        CHECK(log.index("transfer.paused") < log.index("failure.detected"));
        CHECK(log.index("failure.detected") < log.index("task.reassigned"));
        CHECK(r.at("attempt_history").at(1).at("input").at("during_gap_bytes") == 0);
    }
}

TEST_CASE("Stopped processes can regain health or lose ownership on expiry", "[recovery-process]") {
    auto plan = quick(Scenario::crash);
    plan.policy.heartbeat_ms = 50;
    plan.policy.suspect_ms = 350;
    plan.policy.timeout_ms = 1200;
    Log log;
    SECTION("reply after suspicion") {
        plan.fault = Fault::temporary;
        const auto r = log.run(plan);
        CHECK(r.at("accepted") == 1);
        CHECK(log.index("worker.suspected") < log.index("worker.restored"));
        CHECK(r.at("reassignments") == 0);
    }
    SECTION("no reply") {
        plan.fault = Fault::hung;
        const auto r = log.run(plan);
        CHECK(r.at("accepted") == 1);
        CHECK(r.at("failure_history").at(0).at("reason") == "worker_unresponsive");
        CHECK(log.index("worker.suspected") < log.index("attempt.invalidated"));
        CHECK(r.at("attempts") == 2);
    }
}

TEST_CASE("Reaping and new registration precede assignment after restart", "[recovery-process]") {
    Log log;
    const auto r = log.run(quick(Scenario::restart));
    CHECK(r.at("accepted") == 1);
    CHECK(r.at("attempts") == 1);
    CHECK(r.at("restarts") == 1);
    CHECK(log.index("worker.exited") < log.index("worker.restarted"));
    CHECK(log.index("worker.restarted") < log.index("task.assigned"));
    const auto& sessions = r.at("sessions");
    REQUIRE(sessions.size() == 3);
    CHECK(sessions.at(1).at("worker") == sessions.at(2).at("worker"));
    CHECK(sessions.at(2).at("incarnation") == 2);
    CHECK(sessions.at(1).at("pid") != sessions.at(2).at("pid"));
}

TEST_CASE("Both stale arrival orders reject actual obsolete output", "[recovery-process]") {
    for (const bool before : {false, true}) {
        Log log;
        auto plan = quick(Scenario::stale);
        if (before)
            plan.fault = Fault::stale_first;
        const auto r = log.run(plan);
        CHECK(r.at("accepted") == 1);
        CHECK(r.at("stale_rejected") == 1);
        CHECK(r.at("duplicates_rejected") == 0);
        CHECK(log.index("task.reassigned") < log.index("result.stale"));
        CHECK((log.index("result.stale") < log.index("result.accepted")) == before);
        CHECK(log.rows.at(log.index("result.stale")).at("bytes") == output_size);
    }
}

TEST_CASE("Lost acknowledgements cannot roll back acceptance or add another result",
          "[recovery-process]") {
    auto plan = quick(Scenario::duplicate);
    Log log;
    SECTION("second actual delivery") {
        const auto r = log.run(plan);
        CHECK(r.at("accepted") == 1);
        CHECK(r.at("duplicates_rejected") == 1);
        CHECK(r.at("payload_bytes") == input_size + 2 * output_size);
        CHECK(log.index("result.accepted") < log.index("result.duplicate"));
    }
    SECTION("exit before acknowledgement") {
        plan.fault = Fault::lost_ack;
        const auto r = log.run(plan);
        CHECK(r.at("accepted") == 1);
        CHECK(r.at("retries") == 0);
        CHECK(log.index("result.accepted") < log.index("ack.lost"));
    }
}

TEST_CASE("Returning to a worker requires a newer incarnation even after another owner",
          "[recovery-unit]") {
    Task t{{}, Clock::now() + 10s};
    t.input_available = true;
    for (auto id : {Id::b, Id::c}) {
        t.assign(id, 1, Clock::now());
        t.invalidate("lost");
        t.transition(State::retrying);
    }
    CHECK_THROWS_AS(t.assign(Id::b, 1, Clock::now()), std::logic_error);
    t.assign(Id::b, 2, Clock::now());
    CHECK(t.owner.attempt == 3);
}

TEST_CASE("Cancellation on either side of the delivery commit preserves the winning outcome",
          "[recovery-process]") {
    volatile std::sig_atomic_t cancel = 0;
    Log log;
    auto plan = quick(Scenario::duplicate);
    bool committed = false;
    const Journal sink = [&](std::string_view line) {
        log.append(line);
        const auto& row = log.rows.back();
        if (row.at("event") == "result.accepted")
            committed = true;
        if (row.at("event") == "transfer.completed" && row.at("transfer") == "ground" && !committed)
            cancel = 1;
    };
    SECTION("before acceptance") {
        CHECK_THROWS_AS(recover(plan, ORBIT_WORKER_PATH, sink, &cancel), Interrupted);
        CHECK(committed == false);
        log.index("task.cancelled");
    }
    SECTION("after acceptance during partial replay") {
        const auto report = recover(
            plan, ORBIT_WORKER_PATH,
            [&](std::string_view line) {
                log.append(line);
                const auto& row = log.rows.back();
                if (row.at("event") == "result.accepted")
                    committed = true;
                if (committed && row.at("event") == "transfer.forwarded")
                    cancel = 1;
            },
            &cancel);
        CHECK(report.at("accepted") == 1);
        CHECK(report.at("attempts") == 1);
        CHECK(report.at("duplicates_rejected") == 0);
        CHECK(report.at("wasted_bytes") == plan.transfer.chunk);
        CHECK(report.at("payload_bytes") == input_size + output_size + plan.transfer.chunk);
    }
    log.clean();
}

TEST_CASE("Duplicate acceptance receipts leave the session available for orderly stop",
          "[recovery-process]") {
    Child child{ORBIT_WORKER_PATH, Id::b, false, 2};
    const auto wire = child.wire(2);
    const Limit limit{Clock::now() + 5s};
    (void)wire.expect(Type::hello, limit);
    wire.send({Type::welcome, 0, frame_limit}, limit);
    (void)wire.expect(Type::ready, limit);
    wire.send({Type::assign, 0, 2}, limit);
    (void)wire.expect(Type::bound, limit);
    const auto data = tile();
    wire.send({Type::receive, 0, checksum(data)}, limit);
    for (std::uint32_t offset = 0; offset < input_size; offset += frame_limit) {
        wire.send({Type::input, offset, 0, frame_limit}, limit,
                  View{data}.subspan(offset, frame_limit));
        (void)wire.expect(Type::received, limit);
    }
    wire.send({Type::execute}, limit);
    (void)wire.expect(Type::started, limit);
    (void)wire.expect(Type::computed, limit);
    wire.send({Type::pull_result, 0, output_size}, limit);
    REQUIRE(verify(data, wire.expect(Type::result, limit, output_size).body));
    wire.send({Type::accepted}, limit);
    wire.send({Type::accepted}, limit);
    child.stop();
}

TEST_CASE("Independent retry and restart budgets stop repeated failures", "[recovery-process]") {
    Log log;
    auto plan = quick(Scenario::exhaustion);
    SECTION("three incarnations") {
        const auto r = log.run(plan);
        CHECK(r.at("attempts") == 3);
        CHECK(r.at("restarts") == 2);
        CHECK(r.at("wasted_bytes") == 3 * input_size);
        CHECK(r.at("accepted") == 0);
        CHECK(r.at("outcome") == "retry_budget_exhausted");
        CHECK(r.at("attempt_history").at(2).at("incarnation") == 3);
    }
    SECTION("restart executable unavailable") {
        plan.fault = Fault::restart_failure;
        const auto r = log.run(plan);
        CHECK(r.at("attempts") == 1);
        CHECK(r.at("restart_tries") == 2);
        CHECK(r.at("restarts") == 0);
        CHECK(r.at("outcome") == "no_eligible_worker");
    }
    SECTION("no eligible worker") {
        plan.policy.restarts = 0;
        const auto r = log.run(plan);
        CHECK(r.at("attempts") == 1);
        CHECK(r.at("outcome") == "no_eligible_worker");
    }
}

TEST_CASE("Overall deadline stops backoff while a scheduled ground wait preserves ownership",
          "[recovery-process]") {
    Log log;
    SECTION("backoff longer than deadline") {
        auto plan = quick(Scenario::crash);
        plan.policy.deadline_ms = 2000;
        plan.policy.backoff_ms = plan.policy.max_backoff_ms = 4000;
        const auto r = log.run(plan);
        CHECK(r.at("attempts") == 1);
        CHECK(r.at("outcome") == "deadline_exceeded");
        CHECK(log.index("retry.scheduled") < log.index("task.failed"));
    }
    SECTION("ground wait outlasts silence timeout") {
        auto plan = quick(Scenario::duplicate);
        plan.policy.heartbeat_ms = 50;
        plan.policy.suspect_ms = 350;
        plan.policy.timeout_ms = 700;
        plan.transfer.ground.open_us = 1'200'000;
        const auto r = log.run(plan);
        CHECK(r.at("accepted") == 1);
        CHECK(r.at("suspicions") == 0);
        CHECK(r.at("attempts") == 1);
        CHECK(r.at("heartbeats") > 0);
    }
}

TEST_CASE("Cancellation during backoff stops all owned workers before another assignment",
          "[recovery-process]") {
    volatile std::sig_atomic_t cancel = 0;
    Log log;
    const auto journal = [&](std::string_view line) {
        log.append(line);
        if (line.find("retry.scheduled") != std::string_view::npos)
            cancel = 1;
    };
    CHECK_THROWS_AS(recover(quick(Scenario::crash), ORBIT_WORKER_PATH, journal, &cancel),
                    Interrupted);
    CHECK(log.index("retry.scheduled") < log.index("task.cancelled"));
    log.clean();
}
} // namespace
