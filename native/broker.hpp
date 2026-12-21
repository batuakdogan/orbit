#pragma once
#include "child.hpp"
#include "runtime.hpp"

#include <algorithm>
#include <cerrno>
#include <nlohmann/json.hpp>
#include <poll.h>
#include <system_error>

namespace orbit::native {
using Json = nlohmann::json;
inline std::int64_t micros(Clock::duration value) {
    return std::chrono::duration_cast<std::chrono::microseconds>(value).count();
}
inline std::string_view label(Id id) {
    return id == Id::a ? "SAT-A" : id == Id::b ? "SAT-B" : "SAT-C";
}
struct History {
    const Journal& stream;
    Deadline origin{Clock::now()};
    std::size_t count{};
    Session session{};
    pid_t pid{};
    std::size_t bound = 8192;

    void event(std::string_view kind, Json fields = Json::object()) {
        if (!stream)
            return;
        if (++count > bound)
            throw std::runtime_error("journal bound exceeded");
        fields["v"] = 1;
        fields["event"] = kind;
        fields["elapsed_us"] = micros(Clock::now() - origin);
        stream(fields.dump() + '\n');
    }
    void worker(Id id, const Child& child, std::string_view kind) {
        Json fields{{"worker", label(id)}, {"pid", child.pid()}};
        if (session.incarnation)
            fields["incarnation"] = session.incarnation;
        event(kind, std::move(fields));
    }
    void task(Id id, std::string_view kind, Json fields = Json::object()) {
        fields["worker"] = label(id);
        fields["task"] = 1;
        fields["attempt"] = session.attempt;
        if (session.incarnation) {
            fields["incarnation"] = session.incarnation;
            fields["pid"] = pid;
        }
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
    std::function<void(Deadline, bool)> supervise{};
    std::function<void()> on_close{};
    std::function<void()> on_chunk{};

    std::int64_t elapsed() const {
        return micros(Clock::now() - assigned);
    }

    void idle(std::int64_t wake_at, bool writing) const {
        const auto wake = assigned + std::chrono::microseconds(wake_at);
        if (supervise) {
            supervise(wake, writing);
            return;
        }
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

    ~Transfer() {
        if (!p_.complete)
            p_.duration = broker_.elapsed() - p_.start;
    }
    Transfer(const Transfer&) = delete;
    Transfer& operator=(const Transfer&) = delete;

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
                Forward gate{[this, target] { wait(target, true); },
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
            if (broker_.on_chunk)
                broker_.on_chunk();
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
    void wait(std::size_t target, bool writing = false) {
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
                if (!open && broker_.on_close)
                    broker_.on_close();
                continue; // journaling may have crossed a boundary
            }
            if (next.reason == Wait::ready) {
                admitted_ = now;
                return;
            }
            broker_.idle(next.wake_us, writing);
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

inline void registration(Id id, Child& child, History& log, Limit limit, std::size_t chunk) {
    const auto wire = child.wire();
    (void)wire.expect(Type::hello, limit);
    log.worker(id, child, "worker.registered");
    wire.send({Type::welcome, 0, chunk}, limit);
    (void)wire.expect(Type::ready, limit);
    log.worker(id, child, "worker.ready");
}

} // namespace orbit::native
