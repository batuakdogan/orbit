#include "orbit/sim/engine.hpp"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstdint>
#include <limits>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace orbit::sim;

void noop(Engine&) {}

TEST_CASE("Time and duration arithmetic stays within the signed microsecond range", "[time]") {
    constexpr auto maximum = std::numeric_limits<std::int64_t>::max();
    constexpr auto tick = Duration::from_us(1);
    constexpr auto end = Time::from_us(maximum);
    static_assert(Time{} + tick == Time::from_us(1));
    static_assert(end - Time{} == Duration::from_us(maximum));

    CHECK_THROWS_AS(Time::from_us(-1), std::invalid_argument);
    CHECK_THROWS_AS(Duration::from_us(-1), std::invalid_argument);
    CHECK_THROWS_AS(Time::from_us(std::numeric_limits<std::uint64_t>::max()), std::overflow_error);
    CHECK_THROWS_AS(end + tick, std::overflow_error);
    CHECK_THROWS_AS(Duration::from_us(maximum) + tick, std::overflow_error);
    CHECK_THROWS_AS(Time{} - end, std::invalid_argument);
    CHECK_THROWS_AS(Duration{} - tick, std::invalid_argument);

    Engine engine;
    CHECK(engine.now() == Time{});
    engine.schedule_at(end, Phase::completion, "end", noop);
    engine.schedule_at(Time::from_us(maximum - 1), Phase::observation, "before", noop);
    REQUIRE(engine.step());
    CHECK(engine.now() + tick == end);
    REQUIRE(engine.step());
    CHECK(engine.now() == end);
    CHECK(!engine.step());
    CHECK(engine.now() == end);
}

TEST_CASE("Event admission rejects invalid entries without consuming IDs", "[engine]") {
    Engine engine;
    // Exercise rejection of a representable byte outside the seven named phases.
    constexpr Phase unknown{7}; // NOLINT(clang-analyzer-optin.core.EnumCastOutOfRange)
    CHECK_THROWS_AS(engine.schedule_at({}, unknown, "bad", noop), std::invalid_argument);
    CHECK_THROWS_AS(engine.schedule_at({}, Phase::submission, "empty", {}), std::invalid_argument);
    for (const auto* kind : {"", "a\"b", "a\\b", "a\nb", "a b"}) {
        CAPTURE(kind);
        CHECK_THROWS_AS(engine.schedule_at({}, Phase::submission, kind, noop),
                        std::invalid_argument);
    }
    CHECK(engine.pending() == 0);
    CHECK(engine.schedule_at({}, Phase::submission, "valid.A_b-2", noop).id() == 1);
}

TEST_CASE("All seven phases precede the next tick and break ties by insertion", "[ordering]") {
    constexpr std::array phases{Phase::completion, Phase::disruption, Phase::recovery,
                                Phase::submission, Phase::deadline,   Phase::scheduling,
                                Phase::observation};
    std::vector<int> seen;
    Engine engine;
    const auto enqueue = [&](Time when, Phase phase, int value) {
        engine.schedule_at(when, phase, "mark", [&, value](Engine&) { seen.push_back(value); });
    };

    enqueue(Time::from_us(1), Phase::completion, 8);
    for (std::size_t i = phases.size(); i > 0; --i) {
        enqueue({}, phases[i - 1], static_cast<int>(i - 1));
    }
    enqueue({}, Phase::submission, 7);

    CHECK(engine.run().reason == StopReason::empty);
    CHECK(seen == std::vector<int>{0, 1, 2, 3, 7, 4, 5, 6, 8});
}

TEST_CASE("Phase and time constraints survive handler insertion, pause and step", "[engine]") {
    std::vector<int> seen;
    Engine engine;
    constexpr auto at = Time::from_us(5);
    engine.schedule_at(at, Phase::submission, "parent", [&](Engine& current) {
        CHECK(current.now() == at);
        CHECK_THROWS_AS(current.schedule_at(Time{}, Phase::observation, "past", noop),
                        std::invalid_argument);
        CHECK_THROWS_AS(current.schedule_at(at, Phase::recovery, "earlier", noop),
                        std::invalid_argument);
        current.schedule_at(at + Duration{}, Phase::submission, "child",
                            [&](Engine&) { seen.push_back(2); });
        current.schedule_at(at, Phase::deadline, "later", [&](Engine&) { seen.push_back(3); });
        current.request_pause();
        seen.push_back(0);
    });
    engine.schedule_at(at, Phase::submission, "peer", [&](Engine&) { seen.push_back(1); });

    const auto result = engine.run();
    CHECK(result.reason == StopReason::paused);
    CHECK(result.executed == 1);
    CHECK(seen == std::vector<int>{0});
    CHECK_THROWS_AS(engine.schedule_at(at, Phase::completion, "early", noop),
                    std::invalid_argument);
    REQUIRE(engine.step());
    CHECK(seen == std::vector<int>{0, 1});
    CHECK_THROWS_AS(engine.schedule_at(at, Phase::recovery, "early", noop), std::invalid_argument);
    engine.schedule_at(at + Duration::from_us(1), Phase::completion, "next",
                       [&](Engine&) { seen.push_back(4); });
    CHECK(engine.run().executed == 3);
    CHECK(seen == std::vector<int>{0, 1, 2, 3, 4});
    CHECK_THROWS_AS(engine.schedule_at(Time{}, Phase::completion, "past", noop),
                    std::invalid_argument);
}

TEST_CASE("An inclusive horizon drains newly eligible work and never advances idle time",
          "[engine]") {
    Engine engine;
    constexpr auto at = Time::from_us(20);
    CHECK(engine.run_until(at).reason == StopReason::empty);
    CHECK(engine.now() == Time{});

    engine.schedule_at(at, Phase::completion, "parent", [](Engine& current) {
        current.schedule_at(current.now(), Phase::scheduling, "child", noop);
    });
    engine.schedule_at(at, Phase::disruption, "peer", noop);
    engine.schedule_at(Time::from_us(21), Phase::completion, "next", noop);
    const auto before = engine.run_until(Time::from_us(19));
    CHECK(before.reason == StopReason::horizon);
    CHECK(before.executed == 0);
    CHECK(engine.now() == Time{});

    const auto through = engine.run_until(at);
    CHECK(through.reason == StopReason::horizon);
    CHECK(through.executed == 3);
    CHECK(engine.now() == at);
    CHECK(engine.pending() == 1);
    CHECK_THROWS_AS(engine.run_until(Time::from_us(19)), std::invalid_argument);
    engine.schedule_at(at, Phase::observation, "observe", noop);
    CHECK(engine.run_until(engine.now()).executed == 1);
    CHECK(engine.run_until(Time::from_us(100)).reason == StopReason::empty);
    CHECK(engine.now() == Time::from_us(21));
}

TEST_CASE("Cancellation is scoped to one engine and one live generation", "[cancellation]") {
    Engine::Handle stale;
    {
        Engine previous;
        stale = previous.schedule_at({}, Phase::completion, "old", noop);
    }
    Engine engine;
    Engine other;
    auto first = engine.schedule_at({}, Phase::completion, "old",
                                    [](Engine&) { FAIL("obsolete completion ran"); });
    auto foreign = other.schedule_at({}, Phase::completion, "other", noop);
    CHECK(first.id() == foreign.id());
    CHECK(!engine.cancel({}));
    CHECK(!engine.cancel(stale));
    CHECK(!engine.cancel(foreign));
    CHECK(engine.cancel(first));
    auto replacement = engine.schedule_at(Time::from_us(12), Phase::completion, "new", noop);
    CHECK(!engine.cancel(first));
    CHECK(replacement.id() != first.id());
    CHECK(engine.cancelled() == 1);
    CHECK(engine.pending() == 1);
    REQUIRE(engine.step());
    CHECK(engine.now() == Time::from_us(12));
    CHECK(!engine.cancel(first));
    CHECK(!engine.cancel(replacement));
    CHECK(!engine.step());
    CHECK(other.step());
}

TEST_CASE("Cancelled entries release captured resources before heap cleanup", "[cancellation]") {
    Engine engine;
    auto resource = std::make_shared<int>(1);
    const std::weak_ptr<int> witness{resource};
    auto handle = engine.schedule_at(Time::from_us(90), Phase::observation, "hold",
                                     [resource](Engine&) { FAIL("cancelled action ran"); });
    resource.reset();
    REQUIRE(!witness.expired());
    REQUIRE(engine.cancel(handle));
    CHECK(witness.expired());
    CHECK(engine.pending() == 0);
    CHECK(engine.run_until(Time::from_us(10)).reason == StopReason::empty);
    CHECK(!engine.step());
    CHECK(engine.now() == Time{});
}

TEST_CASE("Cancellation is recorded before capture cleanup cancels another event",
          "[cancellation][journal]") {
    std::ostringstream journal;
    Engine engine{journal};
    const auto child = engine.schedule_at({}, Phase::submission, "child", noop);
    auto cleanup =
        std::shared_ptr<void>{nullptr, [&engine, child](void*) { engine.cancel(child); }};
    const auto parent = engine.schedule_at({}, Phase::submission, "parent", [cleanup](Engine&) {});
    cleanup.reset();

    REQUIRE(engine.cancel(parent));
    CHECK(engine.cancelled() == 2);
    CHECK(engine.pending() == 0);
    const auto history = journal.str();
    REQUIRE(history.find("child") != std::string::npos);
    CHECK(history.find("parent") < history.find("child"));
    CHECK(!engine.step());
}

TEST_CASE("A running handler can cancel pending work exactly once", "[cancellation]") {
    Engine engine;
    Engine::Handle self;
    const auto victim = engine.schedule_at({}, Phase::observation, "victim",
                                           [](Engine&) { FAIL("cancelled by an earlier phase"); });
    self = engine.schedule_at({}, Phase::disruption, "cancel", [&](Engine& current) {
        CHECK(current.pending() == 1);
        CHECK(!current.cancel(self));
        CHECK(current.cancel(victim));
        CHECK(!current.cancel(victim));
    });
    CHECK(engine.run().executed == 1);
    CHECK(engine.pending() == 0);
    CHECK(engine.cancelled() == 1);
}

TEST_CASE("All execution entry points reject recursion without disturbing the outer loop",
          "[engine]") {
    Engine engine;
    CHECK_THROWS_AS(engine.request_pause(), std::logic_error);
    engine.schedule_at({}, Phase::completion, "nested", [](Engine& current) {
        CHECK_THROWS_AS(current.step(), std::logic_error);
        CHECK_THROWS_AS(current.run(), std::logic_error);
        CHECK_THROWS_AS(current.run_until({}), std::logic_error);
    });
    engine.schedule_at({}, Phase::observation, "after", noop);
    CHECK(engine.run().executed == 2);
}

TEST_CASE("A throwing handler is consumed and its completed changes survive", "[engine]") {
    std::ostringstream journal;
    Engine engine{journal};
    auto failed =
        engine.schedule_at(Time::from_us(3), Phase::scheduling, "fail", [](Engine& current) {
            current.schedule_at(current.now(), Phase::observation, "child", noop);
            current.request_pause();
            throw std::runtime_error("handler error");
        });
    CHECK_THROWS_AS(engine.run(), std::runtime_error);
    CHECK(!engine.cancel(failed));
    CHECK(engine.now() == Time::from_us(3));
    CHECK(engine.pending() == 1);
    CHECK_THROWS_AS(engine.schedule_at(engine.now(), Phase::deadline, "early", noop),
                    std::invalid_argument);
    CHECK(journal.str().ends_with("\"outcome\":\"failed\"}\n"));
    CHECK(engine.run().reason == StopReason::empty);
    CHECK(journal.str().ends_with("\"outcome\":\"executed\"}\n"));
}

void repeat(Engine& engine) {
    engine.schedule_at(engine.now(), Phase::submission, "repeat", repeat);
}

TEST_CASE("Explicit budgets bound a self-scheduling chain without discarding work", "[engine]") {
    Engine engine;
    repeat(engine);
    CHECK(engine.run(0).reason == StopReason::budget);
    const auto limited = engine.run_until({}, 25);
    CHECK(limited.reason == StopReason::budget);
    CHECK(limited.executed == 25);
    CHECK(engine.now() == Time{});
    CHECK(engine.pending() == 1);
    CHECK(engine.run(3).executed == 3);
    CHECK(engine.pending() == 1);
}

} // namespace
