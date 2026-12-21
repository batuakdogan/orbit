#include "runtime.hpp"
#include "child.hpp"

#include <algorithm>
#include <cerrno>
#include <nlohmann/json.hpp>
#include <poll.h>
#include <system_error>

namespace orbit::native {
using Json = nlohmann::json;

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
std::int64_t micros(Clock::duration value) {
    return std::chrono::duration_cast<std::chrono::microseconds>(value).count();
}
std::string_view label(Id id) {
    return id == Id::a ? "SAT-A" : "SAT-B";
}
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

struct History {
    const Journal& stream;
    Deadline origin{Clock::now()};
    std::size_t count{};

    void event(std::string_view kind, Json fields = Json::object()) {
        if (!stream)
            return;
        if (++count > 8192)
            throw std::runtime_error("journal bound exceeded");
        fields["v"] = 1;
        fields["event"] = kind;
        fields["elapsed_us"] = micros(Clock::now() - origin);
        stream(fields.dump() + '\n');
    }
    void worker(Id id, const Child& child, std::string_view kind) {
        event(kind, {{"worker", label(id)}, {"pid", child.pid()}});
    }
    void task(Id id, std::string_view kind, Json fields = Json::object()) {
        fields["worker"] = label(id);
        fields["task"] = 1;
        fields["attempt"] = 1;
        event(kind, std::move(fields));
    }
};

struct Progress {
    std::size_t bytes{}, before{}, during{}, after{};
    std::int64_t start{}, duration{}, contact_wait{}, pacing_wait{};
    unsigned pauses{};
    bool complete{};

    Json report() const {
        return {{"bytes", bytes},
                {"before_gap_bytes", before},
                {"during_gap_bytes", during},
                {"after_gap_bytes", after},
                {"contact_wait_us", contact_wait},
                {"pacing_wait_us", pacing_wait},
                {"interruptions", pauses},
                {"duration_us", duration},
                {"completed", complete}};
    }
};

struct Broker {
    Wire source, destination;
    Deadline assigned;
    Limit limit;
    History& log;

    std::int64_t elapsed() const {
        return micros(Clock::now() - assigned);
    }

    void idle(std::int64_t wake_at) const {
        const auto wake = assigned + std::chrono::microseconds(wake_at);
        pollfd sockets[]{{source.fd(), POLLIN, 0}, {destination.fd(), POLLIN, 0}};
        while (Clock::now() < wake) {
            limit.check();
            const auto rc = ::poll(sockets, 2, limit.timeout_ms(wake));
            if (rc < 0 && errno != EINTR)
                throw std::system_error(errno, std::generic_category(), "broker poll");
            if (rc > 0)
                throw Disconnect("unexpected data or disconnect while awaiting contact");
        }
    }
};

// One outstanding credit at a time. The sender retains the object. The broker
// never requests the next chunk before the previous one has been consumed.
class Transfer {
  public:
    Transfer(const Broker& broker, const Route& route, Id executor, bool input, Progress& progress)
        : broker_(broker), route_(route), executor_(executor), input_(input), p_(progress) {
        p_.start = broker_.elapsed();
        event("transfer.started");
    }

    void forward(std::size_t chunk, Bytes& ground) {
        const auto size = input_ ? input_size : output_size;
        while (p_.bytes < size) {
            const auto count = std::min(chunk, size - p_.bytes);
            const auto offset = static_cast<std::uint32_t>(p_.bytes);
            const auto target = p_.bytes + count;
            wait(target);
            const auto sender = input_ || executor_ == Id::a ? broker_.source : broker_.destination;
            sender.send({input_ ? Type::pull_input : Type::pull_result, offset, count},
                        broker_.limit);
            const auto f = sender.expect(input_ ? Type::input : Type::result, broker_.limit, count);
            if (f.header.offset != offset || f.body.size() != count)
                throw std::runtime_error("chunk does not match broker credit");
            if (input_) {
                // Header metadata is not payload. Recheck after every partial write or EAGAIN.
                Forward gate{[this, target] { wait(target); },
                             [this](std::size_t n) { record(n); }};
                broker_.destination.send(f.header, broker_.limit, f.body, &gate);
                const auto ack = broker_.destination.expect(Type::received, broker_.limit);
                if (ack.header.offset != target)
                    throw std::runtime_error("bad reconstruction offset");
            } else {
                wait(target);
                ground.insert(ground.end(), f.body.begin(), f.body.end());
                record(count);
            }
        }
        p_.duration = broker_.elapsed() - p_.start;
        p_.complete = true;
        event("transfer.completed");
    }

  private:
    void event(std::string_view kind) const {
        broker_.log.task(executor_, kind,
                         {{"transfer", input_ ? "input" : "ground"},
                          {"bytes", p_.bytes},
                          {"task_elapsed_us", broker_.elapsed()}});
    }
    void wait(std::size_t target) {
        for (;;) {
            broker_.limit.check();
            const auto now = broker_.elapsed();
            const auto next = admission(route_, p_.start, now, target);
            const auto open = next.reason != Wait::contact;
            if (!open_ || open != *open_) {
                open_ = open;
                event(open ? "contact.opened" : "contact.closed");
                if (p_.bytes) {
                    if (!open)
                        ++p_.pauses;
                    event(open ? "transfer.resumed" : "transfer.paused");
                }
                continue; // journaling may have crossed a boundary
            }
            if (next.reason == Wait::ready) {
                admitted_ = now;
                return;
            }
            broker_.idle(next.wake_us);
            auto& total = open ? p_.pacing_wait : p_.contact_wait;
            total += broker_.elapsed() - now;
        }
    }
    void record(std::size_t bytes) {
        p_.bytes += bytes;
        if (route_.gap) {
            if (admitted_ < route_.gap->close_us)
                p_.before += bytes;
            else if (admitted_ < route_.gap->reopen_us)
                p_.during += bytes;
            else
                p_.after += bytes;
        }
        if (broker_.log.stream)
            broker_.log.task(executor_, "transfer.forwarded",
                             {{"transfer", input_ ? "input" : "ground"},
                              {"admitted_us", admitted_},
                              {"delta_bytes", bytes},
                              {"bytes", p_.bytes}});
    }
    const Broker& broker_;
    const Route& route_;
    Id executor_;
    bool input_;
    Progress& p_;
    std::optional<bool> open_;
    std::int64_t admitted_{};
};

void registration(Id id, Child& child, History& log, Limit limit, std::size_t chunk) {
    const auto wire = child.wire();
    (void)wire.expect(Type::hello, limit);
    log.worker(id, child, "worker.registered");
    wire.send({Type::welcome, 0, chunk}, limit);
    (void)wire.expect(Type::ready, limit);
    log.worker(id, child, "worker.ready");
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
