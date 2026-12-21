#include "supervision.hpp"

namespace orbit::native {
Supervisor::Supervisor(const Plan& settings, History& history, Limit overall,
                       const std::string& path)
    : plan(settings), log(history), limit{overall.end, overall.cancel, this}, executable(path) {}

void Supervisor::event(const Slot& slot, std::string_view kind, Json fields) {
    fields["worker"] = label(slot.id);
    fields["incarnation"] = slot.tag.incarnation;
    if (slot.child)
        fields["pid"] = slot.child->pid();
    log.event(kind, std::move(fields));
}

void Supervisor::start(Slot& slot) {
    limit.check();
    if (slot.child)
        throw std::logic_error("duplicate live worker");
    slot.tag = {next_id(slot.tag.incarnation), 1};
    slot.suspected = false;
    slot.probe_sent.reset();
    const Limit startup{std::min(limit.end, Clock::now() + Millis(plan.policy.startup_ms)),
                        limit.cancel, this};
    // Integration-test fault: a real spawn failure on every replacement.
    const bool bad_path = plan.fault == Fault::restart_failure && slot.tag.incarnation > 1;
    slot.child = std::make_unique<Child>(bad_path ? executable + "/missing" : executable, slot.id,
                                         false, slot.tag.incarnation);
    ++spawned;
    sessions.push_back({{"worker", label(slot.id)},
                        {"incarnation", slot.tag.incarnation},
                        {"pid", slot.child->pid()}});
    event(slot, "worker.spawned");
    auto wire = slot.wire();
    (void)wire.expect(Type::hello, startup);
    event(slot, "worker.registered");
    wire.send({Type::welcome, 0, plan.transfer.chunk}, startup);
    (void)wire.expect(Type::ready, startup);
    slot.ready = true;
    event(slot, "worker.ready");
}

Slot& Supervisor::lookup(int fd) {
    for (auto* slot : slots)
        if (slot->child && slot->fd() == fd)
            return *slot;
    throw std::logic_error("unknown worker descriptor");
}
void Supervisor::progress(int fd, Type type) {
    auto& slot = lookup(fd);
    slot.last = Clock::now();
    if (type == Type::pong) {
        if (!slot.probe_sent)
            throw std::invalid_argument("unsolicited heartbeat");
        slot.probe_sent.reset();
        ++heartbeats;
        event(slot, "worker.heartbeat");
    }
    if (slot.suspected) {
        slot.suspected = false;
        event(slot, "worker.restored");
    }
}
void Supervisor::disconnected(int fd) {
    auto& slot = lookup(fd);
    event(slot, "worker.disconnected");
    throw Lost(slot.id, slot.child->exited() ? "worker_exited" : "connection_lost");
}
void Supervisor::observe(Slot& slot) {
    if (!slot.ready || !slot.child->exited())
        return;
    if (&slot == active || slot.id == Id::a)
        throw Lost(slot.id, "worker_exited");
    ++failures;
    retire(slot, false);
}
void Supervisor::check() {
    limit.check();
    for (auto* slot : slots)
        observe(*slot);
}
void Supervisor::pending(int fd, Deadline since) {
    auto& slot = lookup(fd);
    // A poll timeout on a frame is a progress timeout. Contact waits never enter here.
    limit.check();
    if (slot.child->exited())
        throw Lost(slot.id, "worker_exited");
    // A source request in flight must drain before revoking its destination.
    // The source itself cannot be recovered from a different worker.
    if (&slot != &source && source.ready && source.child->exited())
        throw Lost(source.id, "worker_exited");
    if (&slot != &source && active && active != &slot && active->ready && active->child->exited())
        throw Lost(active->id, "worker_exited");
    const auto status = health(plan.policy, Clock::now() - since);
    if (status != Health::healthy && !slot.suspected) {
        slot.suspected = true;
        ++suspicions;
        event(slot, "worker.suspected");
        if (restore_probe && &slot == active) {
            slot.child->signal(SIGCONT);
            restore_probe = false;
        }
    }
    if (status == Health::expired)
        throw Lost(slot.id, "worker_unresponsive");
}

void Supervisor::probe(Slot& slot) {
    if (slot.probe_sent)
        return;
    slot.probe_sent = Clock::now();
    slot.wire().send({Type::ping}, limit);
}
void Supervisor::idle(Deadline until, bool writing) {
    const auto period = Millis(plan.policy.heartbeat_ms);
    while (Clock::now() < until) {
        check();
        auto wake = until;
        std::array<pollfd, 3> peers{};
        std::size_t count = 0;
        for (auto* slot : slots) {
            if (!slot->ready)
                continue;
            // Never splice a heartbeat into a partially written data frame.
            if (!writing || slot != active) {
                if (Clock::now() >= slot->last + period) {
                    try {
                        if (slot->probe_sent) {
                            pollfd peer{slot->fd(), POLLIN, 0};
                            // Prefer a queued response to a timer after scheduling delay.
                            if (::poll(&peer, 1, 0) == 0)
                                pending(slot->fd(), *slot->probe_sent);
                        } else
                            probe(*slot);
                    } catch (const Lost& loss) {
                        if (loss.worker != slot->id || slot == active || slot == &source)
                            throw;
                        ++failures;
                        retire(*slot, false);
                        continue;
                    }
                }
                if (!slot->probe_sent)
                    wake = std::min(wake, slot->last + period);
            }
            peers.at(count++) = {slot->fd(), POLLIN, 0};
        }
        const auto rc = ::poll(peers.data(), static_cast<nfds_t>(count), limit.timeout_ms(wake));
        if (rc < 0 && errno != EINTR)
            throw std::system_error(errno, std::generic_category(), "supervision poll");
        if (rc > 0)
            for (const auto& peer : peers) {
                if (!peer.revents)
                    continue;
                auto& slot = lookup(peer.fd);
                try {
                    if (slot.probe_sent) {
                        (void)slot.wire().expect(Type::pong, limit);
                        continue;
                    }
                    disconnected(peer.fd);
                } catch (const Lost& loss) {
                    if (loss.worker != slot.id || &slot == active || &slot == &source)
                        throw;
                }
                ++failures;
                retire(slot, false);
            }
    }
    check();
}

void Supervisor::pause(Slot& slot, bool restore) {
    if (!slot.child->suspend(limit))
        throw Lost(slot.id, "worker_exited");
    restore_probe = restore;
    event(slot, "fault.paused");
    probe(slot);
    (void)slot.wire().expect(Type::pong, limit);
}
void Supervisor::request_crash(Slot& slot) {
    injected = Clock::now();
    slot.child->signal(SIGKILL);
    event(slot, "fault.injected", {{"injection_us", micros(*injected - log.origin)}});
}
void Supervisor::inject(Slot& slot) {
    request_crash(slot);
    // Observe termination independently of the injection request.
    while (!slot.child->exited()) {
        limit.check();
        ::poll(nullptr, 0, 1);
    }
    throw Lost(slot.id, "worker_exited");
}

void Supervisor::retire(Slot& slot, bool graceful) {
    if (!slot.child)
        return;
    slot.ready = false;
    auto& child = *slot.child;
    bool stopped = false;
    if (graceful && !child.exited()) {
        event(slot, "worker.stopping");
        try {
            if (slot.probe_sent) {
                (void)slot.wire().expect(Type::pong,
                                         {Clock::now() + Millis(plan.policy.shutdown_ms)});
                slot.probe_sent.reset();
            }
            child.stop(Millis(plan.policy.shutdown_ms));
            stopped = true;
        } catch (const std::invalid_argument&) {
            // A cancelled request may still have a response queued ahead of STOPPED.
            event(slot, "worker.unfinished_response");
        } catch (const std::runtime_error&) {
            event(slot, "worker.stop_failed");
        }
    }
    if (!child.exited())
        child.signal(SIGKILL);
    const int status = child.wait({Clock::now() + 1s});
    ++reaped;
    event(slot, stopped ? "worker.stopped" : "worker.exited", {{"status", status}});
    slot.child.reset();
}
void Supervisor::shutdown() {
    for (auto* slot : slots)
        retire(*slot, slot->ready && !slot->suspected);
}
} // namespace orbit::native
