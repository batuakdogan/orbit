#include "child.hpp"
#include "runtime.hpp"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <cerrno>
#include <future>
#include <numeric>
#include <sstream>
#include <sys/socket.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

namespace {
using namespace orbit::native;
using Json = nlohmann::json;
std::array<std::string, 2> workers() {
    return {ORBIT_WORKER_PATH, ORBIT_WORKER_PATH};
}

Limit deadline() {
    return {Clock::now() + 5s};
}

Journal capture(std::ostringstream& out) {
    return [&out](std::string_view line) { out << line; };
}

std::vector<Json> events(const std::ostringstream& journal) {
    std::istringstream in{journal.str()};
    std::vector<Json> rows;
    std::string line;
    while (std::getline(in, line)) {
        auto event = Json::parse(line);
        if (!rows.empty())
            REQUIRE(event.at("elapsed_us") >= rows.back().at("elapsed_us"));
        rows.push_back(std::move(event));
    }
    return rows;
}

void reaped(pid_t pid) {
    REQUIRE(pid > 0);
    REQUIRE(pid != getpid());
    int status = 0;
    const auto rc = waitpid(pid, &status, WNOHANG);
    const int error = errno;
    REQUIRE(rc == -1);
    REQUIRE(error == ECHILD);
}

void check_children(const Json& report) {
    const auto& ids = report.at("pids");
    REQUIRE(ids.at("SAT-A") != ids.at("SAT-B"));
    reaped(ids.at("SAT-A").get<pid_t>());
    reaped(ids.at("SAT-B").get<pid_t>());
}

TEST_CASE("Block averages use raster order, unsigned sums and integer floor", "[native-unit]") {
    Bytes image(32);
    std::iota(image.begin(), image.end(), 0);
    const Bytes expected{13, 17}; // 13.5 and 17.5
    CHECK(downsample(image, 8, 4) == expected);
    CHECK(downsample(Bytes(16, 255), 4, 4) == Bytes(1, 255));
    CHECK_THROWS_AS(downsample(image, 0, 4), std::invalid_argument);
    CHECK_THROWS_AS(downsample(image, 2, 16), std::invalid_argument);
    CHECK_THROWS_AS(downsample(image, 8, 8), std::invalid_argument);
    CHECK_THROWS_AS(downsample(image, SIZE_MAX - 3, 4), std::invalid_argument);
    const auto original = tile();
    auto result = downsample(original, side, side);
    REQUIRE(result.size() == 256 * 256);
    CHECK(result == downsample(tile(), side, side));
    CHECK(verify(original, result));
    result.back() ^= 1U;
    CHECK(verify(original, result) == false);
    result.pop_back();
    CHECK(verify(original, result) == false);
}

TEST_CASE("Contact gates exclude the closing instant and accumulate only available service",
          "[native-unit]") {
    const Route route{3, 10, Gap{500'010, 900'010}};
    CHECK(admission(route, 0, 9, 1).reason == Wait::contact);
    CHECK(admission(route, 0, 10, 1).wake_us == 333'344);
    CHECK(admission(route, 0, 333'343, 1).reason == Wait::pacing);
    CHECK(admission(route, 0, 333'344, 1).reason == Wait::ready);
    CHECK(admission(route, 0, 500'009, 2).wake_us == 500'010);
    CHECK(admission(route, 0, 500'010, 1).reason == Wait::contact);
    CHECK(admission(route, 0, 900'009, 1).reason == Wait::contact);
    CHECK(admission(route, 0, 900'010, 1).reason == Wait::ready);
    CHECK(admission(route, 0, 900'010, 2).wake_us == 1'066'677);
    CHECK(admission(route, 600'010, 900'010, 3).wake_us == 1'900'010);
    CHECK(admission(route, 1'000'000, 1'000'000, 3).wake_us == 2'000'000);
}

TEST_CASE("Broker admission rejects invalid rates, time windows and memory limits",
          "[native-unit]") {
    auto config = defaults(Demo::interruption);
    SECTION("oversized object") {
        config.max_payload = input_size - 1;
    }
    SECTION("excess credit") {
        config.queue_bytes = config.chunk - 1;
    }
    SECTION("excess queue") {
        config.queue_bytes = frame_limit + 1;
    }
    SECTION("zero rate") {
        config.input.bytes_s = 0;
    }
    SECTION("invalid window") {
        config.input.gap = Gap{10, 10};
    }
    CHECK_THROWS_AS(validate(config), std::invalid_argument);
}

TEST_CASE("IPC headers bind worker, task, attempt, leg, version and checked sizes",
          "[native-unit]") {
    const auto encoded = encode(Id::a, {Type::input, 513, 0, 1024});
    CHECK(encoded[10] == 2);
    CHECK(encoded[11] == 1);
    CHECK(decode(Id::a, encoded).length == 1024);
    CHECK_THROWS_AS(decode(Id::b, encoded), std::invalid_argument);
    for (const unsigned i : {0U, 2U, 3U, 4U, 5U, 6U, 7U, 12U}) {
        auto corrupt = encoded;
        corrupt.at(i) = 255;
        CHECK_THROWS_AS(decode(Id::a, corrupt), std::invalid_argument);
    }
    CHECK_THROWS_AS(encode(Id::a, {Type::pull_input, 0, frame_limit + 1}), std::invalid_argument);
    CHECK_THROWS_AS(encode(Id::b, {Type::result, output_size - 1, 0, 2}), std::invalid_argument);
    CHECK_THROWS_AS(encode(Id::a, {Type::ready, 0, 0, 5}), std::invalid_argument);
}

TEST_CASE("Stream parsing handles fragmented headers and binary bodies followed by another frame",
          "[native-ipc]") {
    auto pair = sockets();
    const Wire receiver{pair[1].get(), Id::a};
    const Bytes body{0, 255, 0, 13, 1};
    const auto first = encode(Id::a, {Type::input, 0, 0, 5});
    const auto second = encode(Id::a, {Type::ready});
    Bytes data(first.begin(), first.end());
    data.insert(data.end(), body.begin(), body.end());
    data.insert(data.end(), second.begin(), second.end());
    const View bytes{data};
    const auto sender = pair[0].get();
    bool sent = true;
    auto writer = std::async(std::launch::async, [&] {
        for (const auto part :
             {bytes.first(3), bytes.subspan(3, header_size), bytes.subspan(header_size + 3)}) {
            if (::send(sender, part.data(), part.size(), 0) != static_cast<ssize_t>(part.size())) {
                sent = false;
                return;
            }
            std::this_thread::sleep_for(5ms); // split test input across reader polls
        }
    });
    CHECK(receiver.expect(Type::input, deadline(), 5).body == body);
    CHECK(receiver.read(deadline()).header.type == Type::ready);
    writer.get();
    CHECK(sent);
}

TEST_CASE("Stream parser fails closed on truncation, excess credit, invalid sequence and EOF",
          "[native-ipc]") {
    auto pair = sockets();
    const Wire sender{pair[0].get(), Id::a}, receiver{pair[1].get(), Id::a};
    const Header header{Type::input, 0, 0, 4};
    const auto bytes = encode(Id::a, header);
    SECTION("header prefix") {
        REQUIRE(::send(sender.fd(), bytes.data(), 3, 0) == 3);
        pair[0].close();
        REQUIRE_THROWS_AS(receiver.read(deadline()), std::runtime_error);
    }
    SECTION("payload prefix") {
        REQUIRE(::send(sender.fd(), bytes.data(), bytes.size(), 0) ==
                static_cast<ssize_t>(header_size));
        REQUIRE(::send(sender.fd(), bytes.data(), 2, 0) == 2);
        pair[0].close();
        REQUIRE_THROWS_AS(receiver.read(deadline()), std::runtime_error);
    }
    SECTION("credit checked before reading a body") {
        REQUIRE(::send(sender.fd(), bytes.data(), bytes.size(), 0) ==
                static_cast<ssize_t>(header_size));
        REQUIRE_THROWS_AS(receiver.read(deadline(), 3), std::invalid_argument);
    }
    SECTION("mismatched lengths") {
        CHECK_THROWS_AS(sender.send(header, deadline(), Bytes(3)), std::invalid_argument);
    }
    SECTION("wrong sequence") {
        sender.send({Type::ready}, deadline());
        CHECK_THROWS_AS(receiver.expect(Type::hello, deadline()), std::invalid_argument);
    }
    SECTION("disconnected peer") {
        pair[1].close();
        CHECK_THROWS_AS(sender.read(deadline()), Disconnect);
        CHECK_THROWS_AS(sender.send({Type::stop}, deadline()), Disconnect);
    }
}

TEST_CASE("Backpressure bounds stalled writes and rechecks admission on every partial write",
          "[native-ipc]") {
    auto pair = sockets();
    const Wire sender{pair[0].get(), Id::b}, receiver{pair[1].get(), Id::b};
    const int small = 4096;
    REQUIRE(setsockopt(sender.fd(), SOL_SOCKET, SO_SNDBUF, &small, sizeof(small)) == 0);
    const Bytes payload(frame_limit, 215);
    const Header header{Type::input, 0, 0, frame_limit};
    SECTION("stalled receiver") {
        REQUIRE_THROWS_AS(sender.send(header, {Clock::now() + 50ms}, payload), Timeout);
    }
    SECTION("receiver makes progress") {
        std::size_t admissions = 0, writes = 0, bytes = 0;
        const Forward gate{[&] { ++admissions; },
                           [&](std::size_t count) {
                               ++writes;
                               bytes += count;
                           }};
        auto writer = std::async(std::launch::async,
                                 [&] { sender.send(header, deadline(), payload, &gate); });
        const auto received = receiver.expect(Type::input, deadline(), frame_limit);
        writer.get();
        CHECK(received.body == payload);
        CHECK(writes > 1);
        CHECK(admissions >= writes);
        CHECK(bytes == payload.size());
    }
}

TEST_CASE("Invalid startup, partial spawn and controller cancellation release owned children",
          "[native-process]") {
    auto paths = workers();
    const auto invalid = std::string{ORBIT_WORKER_PATH} + "/missing";
    std::ostringstream journal;
    std::size_t spawned = 0;
    SECTION("invalid executable") {
        paths[0] = invalid;
        CHECK_THROWS_AS(run(defaults(Demo::local), paths, capture(journal)), std::system_error);
    }
    SECTION("second spawn fails") {
        paths[1] = invalid;
        spawned = 1;
        CHECK_THROWS_AS(run(defaults(Demo::local), paths, capture(journal)), std::system_error);
    }
    SECTION("cancel before registration") {
        volatile std::sig_atomic_t cancelled = 1;
        spawned = 2;
        CHECK_THROWS_AS(run(defaults(Demo::local), paths, capture(journal), &cancelled),
                        Interrupted);
    }
    SECTION("journal failure while forwarding") {
        spawned = 2;
        const Journal broken = [&journal](std::string_view line) {
            if (line.find("transfer.forwarded") != std::string_view::npos)
                throw std::ios_base::failure("injected journal failure");
            journal << line;
        };
        CHECK_THROWS_AS(run(defaults(Demo::offload), paths, broken), std::ios_base::failure);
    }
    std::size_t seen = 0;
    for (const auto& event : events(journal)) {
        if (event.at("event") == "worker.spawned") {
            reaped(event.at("pid").get<pid_t>());
            ++seen;
        }
    }
    CHECK(seen == spawned);
}

TEST_CASE(
    "A real destination rejects premature execution, invalid checksums and duplicate registration",
    "[native-process]") {
    Child child{ORBIT_WORKER_PATH, Id::b};
    const auto wire = child.wire();
    const auto limit = deadline();
    REQUIRE(wire.expect(Type::hello, limit).header.value == 1);
    wire.send({Type::welcome, 0, frame_limit}, limit);
    (void)wire.expect(Type::ready, limit);
    SECTION("duplicate welcome") {
        wire.send({Type::welcome, 0, frame_limit}, limit);
    }
    SECTION("partial input") {
        wire.send({Type::receive}, limit);
        wire.send({Type::input, 0, 0, 4}, limit, Bytes(4));
        REQUIRE(wire.expect(Type::received, limit).header.offset == 4);
        wire.send({Type::execute}, limit);
    }
    SECTION("corrupt complete input") {
        const auto original = tile();
        wire.send({Type::receive, 0, checksum(original) ^ 1U}, limit);
        for (std::uint32_t offset = 0; offset < input_size; offset += frame_limit) {
            wire.send({Type::input, offset, 0, frame_limit}, limit,
                      View{original}.subspan(offset, frame_limit));
            if (offset + frame_limit < input_size)
                (void)wire.expect(Type::received, limit);
        }
    }
    REQUIRE(wire.read(limit).header.type == Type::error);
    CHECK(child.wait(limit) == 1);
    reaped(child.pid());
}

TEST_CASE("Worker enforces negotiated chunk size on both upload and result credits",
          "[native-process]") {
    Child child{ORBIT_WORKER_PATH, Id::a};
    const auto wire = child.wire();
    const auto limit = deadline();
    (void)wire.expect(Type::hello, limit);
    wire.send({Type::welcome, 0, 1024}, limit);
    (void)wire.expect(Type::ready, limit);
    wire.send({Type::source}, limit);
    (void)wire.expect(Type::owned, limit);
    SECTION("input credit") {
        wire.send({Type::pull_input, 0, 1025}, limit);
    }
    SECTION("output credit") {
        wire.send({Type::execute}, limit);
        (void)wire.expect(Type::started, limit);
        (void)wire.expect(Type::computed, limit);
        wire.send({Type::pull_result, 0, 1025}, limit);
    }
    REQUIRE(wire.read(limit).header.type == Type::error);
    CHECK(child.wait(limit) == 1);
}

TEST_CASE("Unresponsive worker times out during stop and is reaped on scope exit",
          "[native-process]") {
    pid_t pid{};
    {
        Child child{ORBIT_WORKER_PATH, Id::b};
        const auto wire = child.wire();
        const auto limit = deadline();
        (void)wire.expect(Type::hello, limit);
        wire.send({Type::welcome, 0, frame_limit}, limit);
        (void)wire.expect(Type::ready, limit);
        pid = child.pid();
        REQUIRE(::kill(pid, SIGSTOP) == 0);
        int status = 0;
        while (::waitpid(pid, &status, WNOHANG | WUNTRACED) == 0) {
            limit.check();
            std::this_thread::sleep_for(5ms);
        }
        REQUIRE(WIFSTOPPED(status));
        CHECK_THROWS_AS(child.stop(), Timeout);
    }
    reaped(pid);
}

TEST_CASE("B transforms a different tile supplied entirely over its socket", "[native-process]") {
    Child child{ORBIT_WORKER_PATH, Id::b};
    const auto wire = child.wire();
    const auto limit = deadline();
    (void)wire.expect(Type::hello, limit);
    wire.send({Type::welcome, 0, frame_limit}, limit);
    (void)wire.expect(Type::ready, limit);

    // A constant tile with two perturbed corners has an analytical result.
    Bytes input(input_size, 137);
    input.front() += 16;
    input.back() -= 32;
    wire.send({Type::receive, 0, checksum(input)}, limit);
    for (std::uint32_t offset = 0; offset < input_size; offset += frame_limit) {
        wire.send({Type::input, offset, 0, frame_limit}, limit,
                  View{input}.subspan(offset, frame_limit));
        REQUIRE(wire.expect(Type::received, limit).header.offset == offset + frame_limit);
    }
    wire.send({Type::execute}, limit);
    (void)wire.expect(Type::started, limit);
    (void)wire.expect(Type::computed, limit);
    wire.send({Type::pull_result, 0, output_size}, limit);
    const auto result = wire.expect(Type::result, limit, output_size);
    Bytes expected(output_size, 137);
    expected.front() = 138;
    expected.back() = 135;
    REQUIRE(result.body == expected);
    wire.send({Type::accepted}, limit);
    child.stop();
    reaped(child.pid());
}

TEST_CASE(
    "Repeated local and offloaded jobs register isolated workers and verify one ground result",
    "[native-process]") {
    for (auto demo : {Demo::local, Demo::offload, Demo::local}) {
        std::ostringstream log;
        auto c = defaults(demo);
        c.chunk = 15000; // short final chunks on both routes
        c.queue_bytes = c.chunk;
        c.ground.open_us = 400'000;
        const auto report = run(c, workers(), capture(log));
        check_children(report);
        const bool local = demo == Demo::local;
        CHECK(report.at("executor") == (local ? "SAT-A" : "SAT-B"));
        CHECK(report.at("verified") == true);
        CHECK(report.at("accepted") == 1);
        CHECK(report.at("ground_transfer").at("bytes") == output_size);
        CHECK(report.at("input_transfer").at("bytes") == (local ? 0 : input_size));
        const auto& ipc = report.at("ipc");
        CHECK(ipc.at("from_a") == (local ? output_size : input_size));
        CHECK(ipc.at("to_b") == (local ? 0 : input_size));
        CHECK(ipc.at("from_b") == (local ? 0 : output_size));
        CHECK(ipc.at("payload_bytes") == (local ? output_size : 2 * input_size + output_size));
        unsigned registered = 0, ready = 0, stopped = 0, verified = 0;
        for (const auto& row : events(log)) {
            const auto& kind = row.at("event");
            if (kind == "worker.registered")
                ++registered;
            if (kind == "worker.ready")
                ++ready;
            if (kind == "worker.stopped")
                ++stopped;
            if (kind == "result.verified")
                ++verified;
            if (kind == "transfer.forwarded" && row.at("transfer") == "ground")
                CHECK(row.at("admitted_us") >= c.ground.open_us);
        }
        CHECK(registered == 2);
        CHECK(ready == 2);
        CHECK(stopped == 2);
        CHECK(verified == 1);
    }
}

TEST_CASE(
    "Interrupted IPC resumes at the acknowledged byte and computes only after full reconstruction",
    "[native-process]") {
    auto config = defaults(Demo::interruption);
    config.input = {1'048'576, 0, Gap{400'000, 800'000}};
    std::ostringstream journal;
    const auto report = run(config, workers(), capture(journal));
    check_children(report);
    const auto& input = report.at("input_transfer");
    CHECK(input.at("before_gap_bytes") > 0);
    CHECK(input.at("during_gap_bytes") == 0);
    CHECK(input.at("after_gap_bytes") > 0);
    CHECK(input.at("interruptions") == 1);
    CHECK(report.at("input_reconstructed") == true);
    CHECK(report.at("verified") == true);
    CHECK(report.at("accepted") == 1);
    std::size_t total = 0;
    std::vector<std::string> observed;
    for (const auto& row : events(journal)) {
        const auto& kind = row.at("event");
        if (kind == "transfer.forwarded" && row.at("transfer") == "input") {
            const auto when = row.at("admitted_us").get<std::int64_t>();
            CHECK((when < 400'000 || when >= 800'000));
            total += row.at("delta_bytes").get<std::size_t>();
            CHECK(row.at("bytes") == total);
        }
        if (kind == "transfer.paused" || kind == "transfer.resumed" || kind == "compute.started" ||
            kind == "compute.completed" || kind == "result.received" || kind == "result.verified" ||
            (kind == "transfer.completed" && row.at("transfer") == "input"))
            observed.push_back(kind.get<std::string>());
        if (kind == "compute.started") {
            REQUIRE(total == input_size);
            CHECK(row.at("worker") == "SAT-B");
            CHECK(row.at("start_us") >= 800'000);
        }
    }
    const std::vector<std::string> expected{
        "transfer.paused",   "transfer.resumed", "transfer.completed", "compute.started",
        "compute.completed", "result.received",  "result.verified"};
    CHECK(observed == expected);
}

TEST_CASE("An exiting worker leaves one incomplete transfer and no accepted result",
          "[native-process]") {
    const auto c = defaults(Demo::worker_exit);
    const auto report = run(c, workers());
    check_children(report);
    CHECK(report.at("outcome") == "worker_exit_detected");
    CHECK(report.at("failed_worker_exit_code") == injected_exit);
    CHECK(report.at("input_transfer").at("bytes") == c.chunk);
    CHECK(report.at("input_transfer").at("completed") == false);
    CHECK(report.at("compute_ns").is_null());
    CHECK(report.at("output_bytes") == 0);
    CHECK(report.at("verified") == false);
    CHECK(report.at("accepted") == 0);
}
} // namespace
