#include "broker.hpp"

namespace orbit::native {

// The reference accumulates each source pixel into its destination bin in raster
// order. No worker code or output bytes participate in calculating expected values.
bool verify(View original, View result) {
    if (original.size() != input_size || result.size() != output_size)
        return false;
    std::vector<unsigned> sums(output_size);
    for (std::size_t i = 0; i < original.size(); ++i)
        sums[i / (4 * side) * (side / 4) + (i % side) / 4] += original[i];
    for (std::size_t i = 0; i < result.size(); ++i)
        if (sums[i] / 16 != result[i])
            return false;
    return true;
}

namespace {
std::string_view name(Demo demo) {
    switch (demo) {
    case Demo::local:
        return "local";
    case Demo::offload:
        return "offload";
    case Demo::interruption:
        return "interruption";
    case Demo::worker_exit:
        return "worker-exit";
    }
    throw std::invalid_argument("unknown demo");
}

void shutdown(Child& child, Id id, History& log) {
    log.worker(id, child, "worker.stopping");
    child.stop();
    log.worker(id, child, "worker.stopped");
}

void compute(const Broker& broker, Id executor, Json& report) {
    const auto wire = executor == Id::a ? broker.source : broker.destination;
    wire.send({Type::execute}, broker.limit);
    const auto start = wire.expect(Type::started, broker.limit).header.value;
    const auto epoch =
        std::chrono::duration_cast<std::chrono::nanoseconds>(broker.assigned.time_since_epoch());
    const auto origin = static_cast<std::uint64_t>(epoch.count());
    if (start < origin || start - origin > static_cast<std::uint64_t>(broker.elapsed() + 1) * 1000)
        throw std::runtime_error("invalid monotonic worker timestamp");
    const auto start_us = (start - origin) / 1000;
    report["compute_start_us"] = start_us;
    broker.log.task(executor, "compute.started", {{"start_us", start_us}});
    const auto duration = wire.expect(Type::computed, broker.limit).header.value;
    report["compute_ns"] = duration;
    broker.log.task(executor, "compute.completed", {{"duration_ns", duration}});
}

struct Transfers {
    Progress input, output;
};
void execute(const Config& c, const Broker& broker, Id executor, View reference,
             std::uint64_t digest, Transfers& transfers, Json& report) {
    auto& [input, output] = transfers;
    Bytes ground;
    if (executor == Id::b) {
        broker.destination.send({Type::receive, 0, digest}, broker.limit);
        Transfer{broker, c.input, executor, true, input}.forward(c.chunk, ground);
        if (c.demo == Demo::worker_exit)
            throw std::runtime_error("worker did not exit during input");
        if (c.demo == Demo::interruption && (!input.before || input.during || !input.after ||
                                             input.pauses != 1 || !input.contact_wait))
            throw std::runtime_error("no verified mid-transfer pause, check rate and gap");
        report["input_reconstructed"] = true;
    }
    compute(broker, executor, report);
    ground.reserve(output_size);
    Transfer{broker, c.ground, executor, false, output}.forward(c.chunk, ground);
    broker.log.task(executor, "result.received", {{"bytes", ground.size()}});
    if (!verify(reference, ground))
        throw std::runtime_error("ground verification failed");
    report["accepted"] = 1;
    report["verified"] = true;
    report["end_to_end_us"] = broker.elapsed();
    broker.log.task(executor, "result.verified", {{"accepted", 1}});
    const auto wire = executor == Id::a ? broker.source : broker.destination;
    wire.send({Type::accepted}, broker.limit);
}
} // namespace

Json run(const Config& c, const std::array<std::string, 2>& executables, const Journal& journal,
         const volatile std::sig_atomic_t* cancel) {
    validate(c);
    History log{journal};
    log.event("runtime.initialized", {{"scenario", name(c.demo)}});
    const Limit startup{log.origin + 5s, cancel};
    Child a{executables[0], Id::a};
    log.worker(Id::a, a, "worker.spawned");
    Child b{executables[1], Id::b, c.demo == Demo::worker_exit};
    log.worker(Id::b, b, "worker.spawned");
    registration(Id::a, a, log, startup, c.chunk);
    registration(Id::b, b, log, startup, c.chunk);
    const auto startup_us = micros(Clock::now() - log.origin);
    const auto reference = tile();
    a.wire().send({Type::source}, startup);
    const auto digest = a.wire().expect(Type::owned, startup).header.value;
    if (digest != checksum(reference))
        throw std::runtime_error("unexpected source tile");
    log.task(Id::a, "input.owned", {{"bytes", input_size}});
    const Id executor = c.demo == Demo::local ? Id::a : Id::b;
    Json report{{"schema", "orbit.native.v1"},
                {"scenario", name(c.demo)},
                {"workers", 2},
                {"pids", {{"SAT-A", a.pid()}, {"SAT-B", b.pid()}}},
                {"executor", label(executor)},
                {"input_bytes", input_size},
                {"startup_us", startup_us},
                {"compute_start_us", nullptr},
                {"compute_ns", nullptr},
                {"verified", false},
                {"accepted", 0},
                {"end_to_end_us", nullptr},
                {"input_reconstructed", nullptr}};
    report["config"] = {{"chunk", c.chunk},
                        {"queue_bytes", c.queue_bytes},
                        {"max_payload", c.max_payload},
                        {"input_bytes_s", c.input.bytes_s},
                        {"ground_bytes_s", c.ground.bytes_s},
                        {"input_open_us", c.input.open_us},
                        {"ground_open_us", c.ground.open_us}};
    if (c.input.gap) {
        report["config"]["close_us"] = c.input.gap->close_us;
        report["config"]["reopen_us"] = c.input.gap->reopen_us;
    }
    Transfers transfers;
    auto& [input, output] = transfers;
    const auto assigned = Clock::now();
    const Broker broker{a.wire(), b.wire(), assigned, {assigned + 30s, cancel}, log};
    log.task(executor, "task.assigned", {{"assignment_us", micros(assigned - log.origin)}});
    bool exited = false;
    try {
        execute(c, broker, executor, reference, digest, transfers, report);
    } catch (const Disconnect&) {
        if (c.demo != Demo::worker_exit || input.bytes != c.chunk || input.complete)
            throw;
        log.worker(Id::b, b, "worker.disconnected");
        const auto code = b.wait({Clock::now() + 1s, cancel});
        if (code != injected_exit)
            throw std::runtime_error("unexpected worker exit status");
        input.duration = broker.elapsed() - input.start;
        exited = true;
        report["input_reconstructed"] = false;
        report["failed_worker_exit_code"] = code;
        log.worker(Id::b, b, "worker.failed");
        log.task(executor, "task.incomplete", {{"bytes", input.bytes}});
    }
    report["task_elapsed_us"] = broker.elapsed();
    report["input_transfer"] = input.report();
    report["ground_transfer"] = output.report();
    report["forwarded_bytes"] = input.bytes + output.bytes;
    report["output_bytes"] = output.bytes;
    report["outcome"] = exited ? "worker_exit_detected" : "verified";
    if (!exited)
        shutdown(b, Id::b, log);
    shutdown(a, Id::a, log);
    report["shutdown"] = {
        {"SAT-A", "stopped"}, {"SAT-B", exited ? "failed" : "stopped"}, {"reaped", 2}};
    const auto& ta = a.traffic();
    const auto& tb = b.traffic();
    report["ipc"] = {{"header_bytes", ta.headers + tb.headers},
                     {"payload_bytes", ta.sent + tb.sent + ta.received + tb.received},
                     {"from_a", ta.received},
                     {"to_a", ta.sent},
                     {"from_b", tb.received},
                     {"to_b", tb.sent}};
    report["runtime_us"] = micros(Clock::now() - log.origin);
    log.event("runtime.shutdown", {{"outcome", report.at("outcome")}, {"reaped", 2}});
    return report;
}
} // namespace orbit::native
