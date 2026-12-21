#include "orbit/sim/engine.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdint>
#include <functional>
#include <iomanip>
#include <locale>
#include <random>
#include <sstream>
#include <string>
#include <vector>

namespace {
using namespace orbit::sim;

void noop(Engine&) {}

TEST_CASE("Canonical journal captures cancellation and boundary ordering", "[journal]") {
    std::ostringstream journal;
    Engine sim{journal};
    const auto at = Time::from_us(10);
    sim.schedule_at(Time::from_us(1'000'000'000'000), Phase::completion, "far", noop);
    auto obsolete = sim.schedule_at(Time::from_us(4), Phase::submission, "obsolete", noop);
    sim.schedule_at(at, Phase::deadline, "deadline", noop);
    sim.schedule_at(at, Phase::disruption, "close", noop);
    sim.schedule_at(at, Phase::completion, "finish", [](Engine& current) {
        current.schedule_at(current.now(), Phase::completion, "accept", noop);
    });
    REQUIRE(sim.cancel(obsolete));
    CHECK(sim.run().executed == 5);
    CHECK(!sim.journal_failed());

    constexpr auto expected =
        R"({"v":1,"at_us":0,"event_us":4,"phase":3,"id":2,"seq":2,"kind":"obsolete","outcome":"cancelled"}
{"v":1,"at_us":10,"event_us":10,"phase":0,"id":5,"seq":5,"kind":"finish","outcome":"executed"}
{"v":1,"at_us":10,"event_us":10,"phase":0,"id":6,"seq":6,"kind":"accept","outcome":"executed"}
{"v":1,"at_us":10,"event_us":10,"phase":1,"id":4,"seq":4,"kind":"close","outcome":"executed"}
{"v":1,"at_us":10,"event_us":10,"phase":4,"id":3,"seq":3,"kind":"deadline","outcome":"executed"}
{"v":1,"at_us":1000000000000,"event_us":1000000000000,"phase":0,"id":1,"seq":1,"kind":"far","outcome":"executed"}
)";
    CHECK(journal.str() == expected);
}

struct GeneratedEvent {
    std::uint32_t tick;
    std::uint32_t phase;
    std::size_t index;
    bool cancelled;
};

struct Sample {
    std::size_t count;
    std::uint32_t seed;
};

std::vector<GeneratedEvent> generate(Sample sample) {
    std::mt19937 random{sample.seed};
    std::vector<GeneratedEvent> inputs;
    inputs.reserve(sample.count);
    for (std::size_t i = 0; i < sample.count; ++i) {
        inputs.push_back({static_cast<std::uint32_t>(random() % 31),
                          static_cast<std::uint32_t>(random() % 7), i, random() % 4 == 0});
    }
    return inputs;
}

std::vector<std::size_t> process(Engine& engine, const std::vector<GeneratedEvent>& inputs) {
    std::vector<std::size_t> order;
    for (const auto& input : inputs) {
        const auto handle =
            engine.schedule_at(Time::from_us(input.tick), static_cast<Phase>(input.phase), "mark",
                               [&order, index = input.index](Engine&) { order.push_back(index); });
        if (input.cancelled) {
            REQUIRE(engine.cancel(handle));
        }
    }
    const auto live = engine.pending();
    CHECK(live + engine.cancelled() == inputs.size());
    CHECK(engine.run().executed == live);
    CHECK(engine.pending() == 0);
    return order;
}

TEST_CASE("Heap order matches a stable reference sort across 4096 insertions", "[ordering]") {
    auto inputs = generate({.count = 4096, .seed = 0x0b17});
    SECTION("Fixed-seed insertion order") {
        REQUIRE(!std::ranges::is_sorted(inputs, std::less{}, &GeneratedEvent::tick));
    }
    SECTION("Chronological insertion") {
        std::ranges::stable_sort(inputs, std::less{}, &GeneratedEvent::tick);
    }
    SECTION("Reverse chronological insertion") {
        std::ranges::stable_sort(inputs, std::greater{}, &GeneratedEvent::tick);
    }

    Engine engine;
    const auto actual = process(engine, inputs);

    // The reference model uses insertion order directly, without the engine's key or heap.
    std::erase_if(inputs, [](const auto& event) { return event.cancelled; });
    std::stable_sort(inputs.begin(), inputs.end(), [](const auto& a, const auto& b) {
        if (a.tick != b.tick) {
            return a.tick < b.tick;
        }
        return a.phase < b.phase;
    });
    REQUIRE(actual.size() == inputs.size());
    for (std::size_t i = 0; i < inputs.size(); ++i) {
        CAPTURE(i, inputs[i].tick, inputs[i].phase);
        REQUIRE(actual[i] == inputs[i].index);
    }
}

class GroupedNumbers : public std::numpunct<char> {
    std::string do_grouping() const override {
        return "\1";
    }
};

TEST_CASE("Independent runs agree byte for byte regardless of sink formatting", "[journal]") {
    const auto inputs = generate({.count = 256, .seed = 2026});
    std::ostringstream baseline;
    Engine first{baseline};
    const auto expected = process(first, inputs);
    REQUIRE(!baseline.str().empty());
    for (int i = 0; i < 3; ++i) {
        std::ostringstream journal;
        journal.imbue(std::locale(std::locale::classic(), new GroupedNumbers));
        journal << std::hex << std::showbase << std::setw(150);
        Engine next{journal};
        CHECK(process(next, inputs) == expected);
        CHECK(journal.str() == baseline.str());
    }

    Engine silent;
    CHECK(process(silent, inputs) == expected);
    CHECK(silent.now() == first.now());
    CHECK(silent.cancelled() == first.cancelled());
}

TEST_CASE("A broken journal does not truncate execution or replace handler errors", "[journal]") {
    std::ostream failed{nullptr};
    Engine engine{failed};
    engine.schedule_at({}, Phase::submission, "event", noop);
    engine.schedule_at({}, Phase::deadline, "next", noop);
    CHECK(engine.run().executed == 2);
    CHECK(engine.journal_failed());

    std::ostringstream throwing;
    throwing.setstate(std::ios::badbit);
    CHECK_THROWS_AS(throwing.exceptions(std::ios::badbit), std::ios_base::failure);
    Engine other{throwing};
    other.schedule_at({}, Phase::completion, "error",
                      [](Engine&) { throw std::invalid_argument("original"); });
    CHECK_THROWS_AS(other.run(), std::invalid_argument);
    CHECK(other.journal_failed());
}

} // namespace
