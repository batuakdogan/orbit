#include "supervision.hpp"

namespace orbit::native {
namespace {
struct Submission {
    Owner owner;
    Bytes data;
};
struct Trial {
    Progress input, output, replay;
    Json computation_ns = nullptr;
    Json record(const Task& task, std::string_view result, Deadline origin) const {
        return {{"worker", label(task.owner.worker)},
                {"incarnation", task.owner.incarnation},
                {"attempt", task.owner.attempt},
                {"assignment_us", micros(task.assigned - origin)},
                {"input", input.report()},
                {"ground", output.report()},
                {"replay_bytes", replay.bytes},
                {"compute_ns", computation_ns},
                {"outcome", result}};
    }
};

struct Measurements {
    unsigned stale{}, duplicates{}, moves{}, invalidated{};
    std::size_t payload{}, retransmitted{}, wasted{};
    Json attempts = Json::array(), losses = Json::array(), restart_times = Json::array();
    std::optional<Deadline> first_injection, detection, accepted;
    void failure(const Lost& loss, Supervisor& pool) {
        detection = loss.when;
        Json row{{"worker", label(loss.worker)},
                 {"reason", loss.cause},
                 {"detected_us", micros(loss.when - pool.log.origin)},
                 {"detection_us", nullptr},
                 {"reassignment_us", nullptr}};
        if (pool.injected) {
            row["detection_us"] = micros(loss.when - *pool.injected);
            if (!first_injection)
                first_injection = pool.injected;
            pool.injected.reset();
        }
        losses.push_back(row);
        pool.log.event("failure.detected", row);
    }
    void account(const Trial& trial, const Task& task, std::string_view result, Deadline origin) {
        const auto bytes = trial.input.bytes + trial.output.bytes;
        payload += bytes + trial.replay.bytes;
        wasted += trial.replay.bytes;
        if (task.owner.attempt > 1)
            retransmitted += trial.input.bytes;
        if (task.state != State::delivered)
            wasted += bytes;
        attempts.push_back(trial.record(task, result, origin));
    }
    Json summary(const Supervisor& pool, const Task& task) const {
        const auto attempts_count = task.owner.attempt;
        const int successes = task.state == State::delivered ? 1 : 0;
        Json r{{"schema", "orbit.recovery.v1"},
               {"scenario", scenario_name(pool.plan.scenario)},
               {"tasks", 1},
               {"state", state_name(task.state)},
               {"outcome", task.reason},
               {"attempts", attempts_count},
               {"retries", attempts_count ? attempts_count - 1 : 0},
               {"successful_attempts", successes},
               {"failed_attempts", attempts_count - successes},
               {"accepted", successes},
               {"verified", successes == 1},
               {"invalidated", invalidated},
               {"worker_failures", pool.failures},
               {"suspicions", pool.suspicions},
               {"heartbeats", pool.heartbeats},
               {"restarts", pool.restarts},
               {"restart_tries", pool.restart_tries},
               {"restart_us", restart_times},
               {"reassignments", moves},
               {"stale_rejected", stale},
               {"duplicates_rejected", duplicates},
               {"retransmitted_input_bytes", retransmitted},
               {"wasted_bytes", wasted},
               {"payload_bytes", payload},
               {"attempt_history", attempts},
               {"failure_history", losses},
               {"sessions", pool.sessions},
               {"spawned", pool.spawned},
               {"reaped", pool.reaped},
               {"cleanup", pool.reaped == pool.spawned},
               {"end_to_end_us", nullptr},
               {"recovery_us", nullptr},
               {"runtime_us", micros(Clock::now() - pool.log.origin)}};
        if (accepted) {
            r["end_to_end_us"] = micros(*accepted - pool.log.origin);
            if (first_injection && *accepted >= *first_injection)
                r["recovery_us"] = micros(*accepted - *first_injection);
        }
        return r;
    }
};

class Run {
    const Plan& plan;
    History log;
    Task task;
    Supervisor pool;
    Measurements stats;
    Bytes reference;
    std::uint32_t digest{};
    std::optional<Submission> delayed;

  public:
    Run(const Plan& settings, const std::string& executable, const Journal& journal,
        const volatile std::sig_atomic_t* cancel)
        : plan(settings), log{journal},
          task(settings.policy, log.origin + Millis(settings.policy.deadline_ms)),
          pool(settings, log, {task.deadline, cancel}, executable) {
        task.cancel = cancel;
        log.bound = 32768;
    }
    Json perform() {
        log.event("task.submitted", {{"task", 1}, {"scenario", scenario_name(plan.scenario)}});
        try {
            prepare();
            while (!task.terminal())
                attempt();
        } catch (const Interrupted&) {
            if (!task.terminal())
                finish("cancelled", State::cancelled);
            pool.shutdown();
            log.event("runtime.shutdown", {{"reaped", pool.reaped}});
            throw;
        } catch (const Timeout&) {
            if (!task.terminal())
                finish(Clock::now() >= task.deadline ? "deadline_exceeded" : "startup_timeout");
        } catch (const Lost& lost) {
            if (!task.terminal()) {
                ++pool.failures;
                if (lost.worker == Id::a)
                    task.input_available = false;
                stats.failure(lost, pool);
                finish(lost.worker == Id::a ? "source_unavailable" : lost.cause);
            }
        }
        pool.shutdown();
        log.event("runtime.shutdown", {{"outcome", task.reason}, {"reaped", pool.reaped}});
        return stats.summary(pool, task);
    }

  private:
    void change(State to, std::string_view kind) {
        const auto previous = task.state;
        task.transition(to);
        log.task(task.owner.worker, kind, {{"from", state_name(previous)}, {"to", state_name(to)}});
    }
    void finish(std::string_view cause, State state = State::failed) {
        task.reason = cause;
        if (cause == "retry_budget_exhausted")
            log.task(task.owner.worker, "retry.exhausted");
        const auto previous = task.state;
        task.transition(state);
        log.event(state == State::failed ? "task.failed" : "task.cancelled",
                  {{"task", 1},
                   {"attempt", task.owner.attempt},
                   {"reason", cause},
                   {"from", state_name(previous)},
                   {"to", state_name(state)}});
    }
    void prepare() {
        pool.start(pool.source);
        pool.start(pool.primary);
        if (plan.scenario == Scenario::crash || plan.scenario == Scenario::stale)
            pool.start(pool.alternate);
        if (plan.scenario == Scenario::restart) {
            try {
                pool.inject(pool.primary);
            } catch (const Lost& loss) {
                stats.failure(loss, pool);
                ++pool.failures;
                pool.retire(pool.primary, false);
                if (!restart())
                    return finish("no_eligible_worker");
            }
        }
        reference = tile();
        digest = checksum(reference);
        const auto source = pool.source.wire();
        source.send({Type::source}, pool.limit);
        if (source.expect(Type::owned, pool.limit).header.value != digest)
            return finish("invalid_input");
        task.input_available = true;
        pool.event(pool.source, "input.retained", {{"bytes", input_size}});
    }
    bool restart() {
        auto& slot = pool.primary;
        while (pool.restart_tries < plan.policy.restarts) {
            const auto start = Clock::now();
            ++pool.restart_tries;
            pool.event(slot, "worker.restart_scheduled", {{"delay_ms", plan.policy.restart_ms}});
            pool.idle(start + Millis(plan.policy.restart_ms));
            try {
                pool.start(slot);
            } catch (const Lost& lost) {
                if (lost.worker != slot.id)
                    throw;
            } catch (const Timeout&) {
                pool.limit.check();
            } catch (const std::system_error& error) {
                // An unsuccessful spawn consumes one restart, never a task attempt.
                pool.event(slot, "worker.spawn_error", {{"code", error.code().value()}});
            }
            if (!slot.ready) {
                pool.event(slot, "worker.restart_failed");
                pool.retire(slot, false);
                continue;
            }
            ++pool.restarts;
            const auto elapsed = micros(Clock::now() - start);
            stats.restart_times.push_back(elapsed);
            pool.event(slot, "worker.restarted", {{"restart_us", elapsed}});
            return true;
        }
        return false;
    }
    Slot* select() {
        pool.check();
        for (auto* slot : {&pool.primary, &pool.alternate}) {
            if (!slot->ready || slot->id == task.owner.worker)
                continue;
            if (task.owner.attempt) {
                // Require a fresh response before handing the sole task to a standby.
                try {
                    pool.probe(*slot);
                    (void)slot->wire().expect(Type::pong, pool.limit);
                } catch (const Lost& loss) {
                    if (loss.worker != slot->id)
                        throw;
                    ++pool.failures;
                    pool.retire(*slot, false);
                    continue;
                }
            }
            return slot;
        }
        if (!pool.primary.child && restart())
            return &pool.primary;
        return nullptr;
    }
    void bind(Slot& slot) {
        slot.wire().send({Type::assign, 0, task.owner.attempt}, pool.limit);
        slot.tag.attempt = task.owner.attempt;
        (void)slot.wire().expect(Type::bound, pool.limit);
    }
    void attempt() {
        auto* slot = select();
        if (!slot)
            return finish("no_eligible_worker");
        pool.active = slot;
        const auto previous = task.state;
        pool.limit.check();
        task.assign(slot->id, slot->tag.incarnation, Clock::now());
        log.session = {task.owner.incarnation, task.owner.attempt};
        log.pid = slot->child->pid();
        if (task.owner.attempt > 1) {
            ++stats.moves;
            if (stats.detection)
                stats.losses.back()["reassignment_us"] = micros(task.assigned - *stats.detection);
        }
        log.task(slot->id, task.owner.attempt == 1 ? "task.assigned" : "task.reassigned",
                 {{"from", state_name(previous)},
                  {"to", "assigned"},
                  {"assignment_us", micros(task.assigned - log.origin)}});
        Trial trial;
        try {
            if (delayed && plan.fault == Fault::stale_first)
                release_delayed();
            bind(pool.source);
            bind(*slot);
            execute(*slot, trial);
        } catch (const Lost& loss) {
            if (task.terminal()) {
                stats.failure(loss, pool);
                ++pool.failures;
                log.task(slot->id, "ack.lost");
            } else {
                stats.account(trial, task, loss.cause, log.origin);
                return recover_attempt(*slot, loss);
            }
        } catch (const Interrupted&) {
            if (task.state != State::delivered)
                throw;
            log.task(slot->id, "ack.interrupted");
        } catch (const Timeout&) {
            stats.account(trial, task,
                          task.state == State::delivered ? "verified" : "deadline_exceeded",
                          log.origin);
            throw;
        }
        stats.account(trial, task, task.reason, log.origin);
    }
    void recover_attempt(Slot& slot, const Lost& loss) {
        stats.failure(loss, pool);
        const auto previous = task.state;
        task.invalidate(loss.cause);
        ++stats.invalidated;
        if (loss.cause == "worker_unresponsive" || loss.cause == "result_timeout")
            log.task(slot.id, "attempt.timeout", {{"stage", state_name(previous)}});
        log.task(
            slot.id, "attempt.invalidated",
            {{"reason", loss.cause}, {"from", state_name(previous)}, {"to", "recovery_pending"}});
        pool.active = nullptr;
        if (loss.worker == Id::a) {
            task.input_available = false;
            ++pool.failures;
            return finish("source_unavailable");
        }
        if (loss.cause != "result_timeout") {
            ++pool.failures;
            pool.retire(slot, false);
        } else {
            // Only a complete broker-held submission survives this attempt.
            pool.retire(slot, true);
        }
        auto reason = task.retry_blocker(Clock::now());
        if (!reason.empty())
            return finish(reason);
        const auto delay = delay_ms(plan.policy, task.owner.attempt);
        log.task(slot.id, "retry.scheduled", {{"delay_ms", delay}});
        pool.idle(Clock::now() + Millis(delay));
        change(State::retrying, "retry.started");
    }
    Verdict present(const Submission& submission) {
        const auto owner = submission.owner;
        const auto previous = task.state;
        const auto verdict = task.submit(owner, reference, submission.data);
        if (verdict == Verdict::accepted) {
            stats.accepted = Clock::now();
            task.reason = "verified";
            log.task(owner.worker, "result.accepted",
                     {{"from", state_name(previous)},
                      {"to", "delivered"},
                      {"bytes", submission.data.size()}});
        } else if (verdict == Verdict::invalid) {
            if (!task.terminal())
                finish("invalid_result");
        } else {
            if (verdict == Verdict::stale)
                ++stats.stale;
            else
                ++stats.duplicates;
            log.event(verdict == Verdict::stale ? "result.stale" : "result.duplicate",
                      {{"task", owner.task},
                       {"worker", label(owner.worker)},
                       {"attempt", owner.attempt},
                       {"incarnation", owner.incarnation},
                       {"current_attempt", task.owner.attempt},
                       {"bytes", submission.data.size()}});
        }
        return verdict;
    }
    void release_delayed() {
        if (!delayed || present(*delayed) != Verdict::stale)
            throw std::logic_error("obsolete result accepted");
        delayed.reset();
    }
    void execute(Slot& slot, Trial& trial) {
        const auto& config = plan.transfer;
        const bool first = task.owner.attempt == 1;
        const auto fault = plan.fault;
        const bool crash = plan.scenario == Scenario::exhaustion ||
                           (first && plan.scenario == Scenario::crash && fault == Fault::scenario);
        auto wire = slot.wire();
        Broker broker{pool.source.wire(), wire, log.origin, pool.limit, log};
        broker.supervise = [this](Deadline wake, bool writing) { pool.idle(wake, writing); };
        broker.on_close = [&] {
            if (first && fault == Fault::outage && trial.input.bytes)
                pool.request_crash(slot);
        };
        broker.on_chunk = [&] {
            if (!first)
                return;
            if ((fault == Fault::input && task.state == State::input) ||
                (fault == Fault::output && task.state == State::output))
                pool.inject(slot);
            if (fault == Fault::source)
                pool.inject(pool.source);
        };
        change(State::input, first ? "input.started" : "retransmission.started");
        wire.send({Type::receive, 0, digest}, pool.limit);
        Submission submission{task.owner, {}};
        Transfer{broker, config.input, slot.id, true, trial.input}.forward(config.chunk,
                                                                           submission.data);
        task.received = trial.input.bytes;
        change(State::ready, first ? "input.reconstructed" : "retransmission.completed");
        if (plan.scenario == Scenario::outage && first &&
            (!trial.input.before || trial.input.during || !trial.input.after ||
             !trial.input.pauses))
            return finish("outage_not_observed");
        if (first && fault == Fault::ready)
            pool.inject(slot);
        if (first && (fault == Fault::hung || fault == Fault::temporary))
            pool.pause(slot, fault == Fault::temporary);
        wire.send({Type::execute, 0, crash ? 1U : 0U}, pool.limit);
        (void)wire.expect(Type::started, pool.limit);
        change(State::computing, "compute.started");
        if (crash) {
            const auto checkpoint = wire.expect(Type::checkpoint, pool.limit);
            log.task(slot.id, "compute.checkpoint",
                     {{"pixels", input_size / 2}, {"checksum", checkpoint.header.value}});
            pool.inject(slot);
        }
        const auto ns = wire.expect(Type::computed, pool.limit).header.value;
        trial.computation_ns = ns;
        change(State::pending, "compute.completed");
        if (first && fault == Fault::pending)
            pool.inject(slot);
        change(State::output, "ground.started");
        Transfer{broker, config.ground, slot.id, false, trial.output}.forward(config.chunk,
                                                                              submission.data);
        task.delivered = trial.output.bytes;
        if (first && plan.scenario == Scenario::stale) {
            delayed = std::move(submission);
            log.task(slot.id, "result.held");
            pool.idle(Clock::now() + 100ms);
            throw Lost(slot.id, "result_timeout");
        }
        if (present(submission) != Verdict::accepted)
            return;
        if (delayed)
            release_delayed();
        if (fault == Fault::lost_ack) {
            pool.inject(slot);
        }
        if (plan.scenario == Scenario::duplicate) {
            log.task(slot.id, "ack.suppressed");
            wire.send({Type::replay}, pool.limit);
            submission.data.clear();
            Transfer{broker, config.ground, slot.id, false, trial.replay}.forward(config.chunk,
                                                                                  submission.data);
            if (present(submission) != Verdict::duplicate)
                throw std::logic_error("expected duplicate");
        }
        wire.send({Type::accepted}, pool.limit);
    }
};
} // namespace
Json recover(const Plan& plan, const std::string& executable, const Journal& journal,
             const volatile std::sig_atomic_t* cancel) {
    validate(plan);
    return Run(plan, executable, journal, cancel).perform();
}
} // namespace orbit::native
