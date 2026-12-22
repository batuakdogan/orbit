#include "orbit/sim/engine.hpp"
#include "scheduling.hpp"

#include <algorithm>
#include <deque>
#include <stdexcept>
#include <utility>

namespace orbit::experiment {

std::string_view name(State state) {
    switch (state) {
    case State::pending:
        return "pending";
    case State::submitted:
        return "submitted";
    case State::assigned:
        return "assigned";
    case State::waiting_input:
        return "waiting_input";
    case State::transferring_input:
        return "transferring_input";
    case State::ready:
        return "ready";
    case State::computing:
        return "computing";
    case State::computed:
        return "computed";
    case State::waiting_downlink:
        return "waiting_downlink";
    case State::downlinking:
        return "downlinking";
    case State::delivered:
        return "delivered";
    case State::failed:
        return "failed";
    }
    throw std::logic_error("invalid task state");
}

namespace {
using sim::Engine;
using sim::Phase;
constexpr unsigned max_attempts = 3;

std::string label(Link link) {
    if (link == Link::AB)
        return "link.AB";
    if (link == Link::AG)
        return "link.AG";
    if (link == Link::BG)
        return "link.BG";
    return "link." + name(link.first) + "." + (link.second ? name(*link.second) : "ground");
}

struct Job {
    explicit Job(const Task& task) : spec{task} {
        result.id = spec.id;
    }
    const Task& spec;
    Result result;
    unsigned attempts{};
    bool input_started{}, down_started{};
    Audit audit;
    bool observe{};
    void note(Time now, std::string action, unsigned fault = 0) {
        if (observe)
            audit.history.push_back(
                {now, std::move(action), result.decision.executor, result.assignments, fault});
    }

    template <State expected> void transition(State next) {
        if (result.state != expected) {
            throw std::logic_error("unexpected lifecycle state for " + spec.id);
        }
        result.state = next;
    }

    std::string event(const std::string& action) const {
        return "task." + spec.id + "." + action;
    }

    std::int64_t payload(Link link) const {
        return link.second ? spec.input_bytes : spec.output_bytes;
    }
};

struct Processor {
    std::deque<Job*> queue;
    Timestamp busy_until;
    Engine::Handle completion;
    unsigned unavailable{}, offline{}, source_outage{};
};

// The (task, link, attempt) tuple identifies a transfer. Only active attempts own a slot.
struct Transfer {
    Job& job;
    Link link;
    unsigned attempt;
    Slot slot;
    Engine::Handle completion;
    bool repeat{};

    std::string event(const std::string& action) const {
        return job.event((link.second ? "input." : "downlink.") + action + "." +
                         std::to_string(attempt));
    }
};

struct Channel {
    std::deque<Job*> queue;
    std::optional<Transfer> active;
    unsigned disruptions{};
};

struct Resources {
    std::map<Satellite, Processor> processors;
    std::map<Link, Channel> channels;

    explicit Resources(const Plan& plan) {
        for (const auto& [node, rate] : plan.compute_rate_units_per_second) {
            processors.try_emplace(node);
            channels.try_emplace(downlink(node));
        }
        for (const auto& contact : plan.contacts)
            channels.try_emplace(contact.window.link);
    }

    // Reproject committed FIFO work at the decision time, using actual progress so far.
    // No future submission, outage schedule or engine handle enters the snapshot.
    Snapshot snapshot(const Plan& plan, const ContactIndex& index, Time now) const {
        Snapshot view{plan, index, now, {}, {}};
        std::map<const Job*, Timestamp> inputs;
        for (const auto& [link, channel] : channels) {
            auto& free = view.links[link];
            if (channel.disruptions == 0) {
                free = now;
            }
            for (const auto* job : channel.queue) {
                if (channel.active && &channel.active->job == job) {
                    free = channel.active->slot.arrival;
                } else {
                    free = predict_arrival(view, link, now, job->payload(link));
                }
                if (link.second) {
                    inputs.emplace(job, free);
                }
            }
        }
        for (const auto& [node, cpu] : processors) {
            if (cpu.unavailable)
                view.unavailable.insert(node);
            auto& free = view.cpu[node];
            free = cpu.busy_until.value_or(now);
            const auto output = downlink(node);
            for (const auto* job : cpu.queue) {
                if (!job->result.compute_start) {
                    // Assignment reserves FIFO position before the input arrives.
                    if (!job->result.input_ready) {
                        const auto arrival = inputs.at(job);
                        if (!arrival) {
                            free = plan.horizon;
                            view.links[output].reset();
                            break;
                        }
                        free = std::max(free, *arrival);
                    }
                    free = free + computation(plan, node, job->spec);
                }
                view.links[output] = predict_arrival(view, output, free, job->spec.output_bytes);
            }
        }
        return view;
    }
};

class Experiment {
  public:
    Experiment(Engine& engine, const Plan& plan, Policy policy)
        : engine_{engine}, plan_{plan}, policy_{policy}, index_{plan.contacts}, resources_{plan} {}

    void submit(Job& job) {
        engine_.schedule_at(job.spec.submission, Phase::submission, job.event("submit"),
                            [this, &job](Engine&) {
                                job.transition<State::pending>(State::submitted);
                                job.note(engine_.now(), "Submitted");
                                submissions_.push_back(&job);
                                wake();
                            });
        engine_.schedule_at(
            job.spec.deadline, Phase::deadline, job.event("deadline"), [&job](Engine& engine) {
                const bool met = job.result.delivery.has_value();
                engine.schedule_at(engine.now(), Phase::deadline,
                                   job.event(met ? "deadline.met" : "deadline.missed"),
                                   [&job, met](Engine&) { job.result.deadline_met = met; });
            });
    }

    void contacts(const std::vector<Interval>& outages) {
        for (const auto& contact : plan_.contacts) {
            engine_.schedule_at(contact.window.start, Phase::recovery,
                                label(contact.window.link) + ".open", [this](Engine&) { wake(); });
        }
        for (const auto& outage : outages) {
            const auto link = outage.link;
            engine_.schedule_at(
                outage.start, Phase::disruption, label(link) + ".down", [this, link](Engine&) {
                    // An outage on an otherwise absent link is private until this event.
                    auto& channel = resources_.channels[link];
                    ++channel.disruptions;
                    if (channel.active) {
                        engine_.schedule_at(engine_.now(), Phase::disruption,
                                            channel.active->event("interrupt"),
                                            [this, link](Engine&) {
                                                // An overlapping injected disruption can already
                                                // have cancelled this transfer at the same tick.
                                                if (resources_.channels.at(link).active)
                                                    interrupt(link);
                                            });
                    }
                });
            engine_.schedule_at(outage.end, Phase::recovery, label(link) + ".recover",
                                [this, link](Engine&) {
                                    --resources_.channels.at(link).disruptions;
                                    wake();
                                });
        }
    }

    void schedule(const Fault& f, unsigned id) {
        const auto label = "fault." + std::to_string(id) + "." + name(f.target.first) + "." +
                           (f.target.second ? name(*f.target.second) : plan_.station);
        engine_.schedule_at(f.start, Phase::disruption, label + ".begin",
                            [this, f, id](Engine&) { change(f, id, true); });
        if (f.end)
            engine_.schedule_at(*f.end, Phase::recovery, label + ".restore",
                                [this, f, id](Engine&) { change(f, id, false); });
    }

    void observe(const Job& job) {
        const auto& result = job.result;
        const std::string deadline =
            result.deadline_met ? (*result.deadline_met ? "met" : "missed") : "pending";
        const auto kind = job.event("final." + std::string{name(result.state)} + "." + deadline);
        engine_.schedule_at(plan_.horizon, Phase::observation, kind, [](Engine&) {});
    }

    void inspect(Inspection& state) const {
        state.active_faults = active_faults_;
        for (const auto& [node, cpu] : resources_.processors) {
            auto& queue = state.processors[node];
            for (const auto* job : cpu.queue)
                queue.push_back(job->spec.id);
        }
        for (const auto& [link, channel] : resources_.channels) {
            const auto window = index_.current_or_next(link, state.now);
            if (window && window->start <= state.now)
                state.visible.push_back(*window);
            if (channel.disruptions)
                state.disrupted.push_back(link);
            if (channel.active) {
                const auto& t = *channel.active;
                const auto executor = t.job.result.decision.executor;
                state.transfers.push_back(
                    {t.job.spec.id, link.second ? t.job.spec.source : executor,
                     link.second ? std::optional{executor} : std::nullopt, t.slot});
            }
        }
    }

  private:
    // Emit journal markers at the same phase as the mutation. The invalidated
    // callbacks are cancelled immediately, before any resource can be reused.
    void marker(const Job& job, const std::string& kind) {
        engine_.schedule_at(engine_.now(), Phase::disruption, job.event(kind), [](Engine&) {});
    }
    void change(const Fault& f, unsigned id, bool begin) {
        if (f.kind == FaultKind::satellite)
            resources_.processors.at(f.target.first).source_outage = begin ? id : 0;
        if (begin)
            active_faults_.push_back(id);
        else
            std::erase(active_faults_, id);
        const auto node = f.target.first;
        const bool offline = f.kind == FaultKind::satellite;
        if (f.kind != FaultKind::cpu) {
            for (auto& [link, ch] : resources_.channels) {
                if (offline ? link.first != node && link.second != node : link != f.target)
                    continue;
                if (f.kind == FaultKind::bandwidth)
                    index_.cap(link, begin ? f.rate : 0);
                else if (begin)
                    ++ch.disruptions;
                else
                    --ch.disruptions;
                if (begin) {
                    for (auto* job : ch.queue)
                        job->note(engine_.now(), "Link affected", id);
                    if (ch.active) {
                        const auto kind = link.second ? "input.interrupt." : "downlink.interrupt.";
                        marker(ch.active->job, kind + std::to_string(ch.active->attempt));
                        interrupt(link, id);
                    }
                }
            }
        }
        if (offline || f.kind == FaultKind::cpu) {
            auto& cpu = resources_.processors.at(node);
            if (begin) {
                ++cpu.unavailable;
                if (offline)
                    ++cpu.offline;
                // A CPU-only outage leaves radios and committed input transfers
                // intact. Invalidate running work, hold queued inputs in FIFO.
                if (!offline)
                    for (auto* job : cpu.queue)
                        if (!job->result.compute_start)
                            job->note(engine_.now(), "Processor held", id);
                while (!cpu.queue.empty() && (offline || cpu.busy_until)) {
                    auto& job = *cpu.queue.front();
                    auto& r = job.result;
                    if (cpu.busy_until) {
                        const auto start = r.compute_start;
                        if (!start || !engine_.cancel(cpu.completion))
                            throw std::logic_error("stale CPU owner");
                        r.cancelled_cpu_us[node] += (engine_.now() - *start).us();
                        cpu.busy_until.reset();
                        r.compute_start.reset();
                    }
                    if (r.state == State::waiting_input)
                        std::erase(resources_.channels.at(pair_link(job.spec.source, node)).queue,
                                   &job);
                    cpu.queue.pop_front();
                    job.note(engine_.now(), "Assignment invalidated", id);
                    marker(job, "invalidated");
                    r.input_ready.reset();
                    job.attempts = 0;
                    if (r.assignments >= max_attempts) {
                        r.state = State::failed;
                        job.note(engine_.now(), "Attempt limit reached", id);
                        marker(job, "exhausted");
                    } else {
                        r.state = State::submitted;
                        r.decision = {};
                        submissions_.push_back(&job);
                    }
                }
            } else {
                --cpu.unavailable;
                if (offline)
                    --cpu.offline;
            }
        }
        if (!begin) {
            submissions_.insert(submissions_.end(), waiting_.begin(), waiting_.end());
            waiting_.clear();
        }
        wake();
    }

    // Coalesce all earlier phases at this tick. Admission commits one choice before the
    // next snapshot. Then each idle resource can start at most its FIFO head.
    void wake() {
        if (!scheduled_) {
            scheduled_ = true;
            engine_.schedule_at(engine_.now(), Phase::scheduling, "dispatch",
                                [this](Engine&) { dispatch(); });
        }
    }

    void dispatch() {
        while (!submissions_.empty()) {
            auto& job = *submissions_.front();
            submissions_.pop_front();
            if (resources_.processors.at(job.spec.source).offline) {
                job.note(engine_.now(), "Waiting for source",
                         resources_.processors.at(job.spec.source).source_outage);
                waiting_.push_back(&job);
                continue;
            }
            Placement record{engine_.now(), Satellite::unassigned, {}};
            const auto decision =
                choose(resources_.snapshot(plan_, index_, engine_.now()), job.spec, policy_,
                       job.observe ? &record.candidates : nullptr);
            if (!decision) {
                job.note(engine_.now(), "Waiting for eligible executor");
                waiting_.push_back(&job);
                continue;
            }
            record.executor = decision->executor;
            const auto action =
                "assign." + std::string{name(policy_)} + "." + name(decision->executor);
            engine_.schedule_at(
                engine_.now(), Phase::scheduling, job.event(action),
                [this, &job, decision, record = std::move(record)](Engine&) mutable {
                    if (job.observe)
                        job.audit.decisions.push_back(std::move(record));
                    assign(job, *decision);
                    dispatch();
                });
            return;
        }
        scheduled_ = false;
        for (auto& [node, cpu] : resources_.processors) {
            if (!cpu.unavailable && !cpu.busy_until && !cpu.queue.empty() &&
                cpu.queue.front()->result.state == State::ready) {
                auto& job = *cpu.queue.front();
                engine_.schedule_at(engine_.now(), Phase::scheduling, job.event("compute.start"),
                                    [this, &job, node](Engine&) { compute(job, node); });
            }
        }
        for (auto& [link, channel] : resources_.channels) {
            if (channel.active || channel.disruptions || channel.queue.empty()) {
                continue;
            }
            auto& job = *channel.queue.front();
            const auto slot = index_.next_slot(link, engine_.now(), job.payload(link));
            if (slot && slot->start == engine_.now()) {
                const Transfer transfer{job, link, job.attempts + 1, *slot, {}};
                engine_.schedule_at(engine_.now(), Phase::scheduling, transfer.event("start"),
                                    [this, transfer](Engine&) { start(transfer); });
            }
        }
    }

    void assign(Job& job, const Decision& decision) {
        job.transition<State::submitted>(State::assigned);
        job.result.decision = decision;
        ++job.result.assignments;
        job.note(engine_.now(), job.result.assignments > 1 ? "Replacement assigned" : "Assigned");
        resources_.processors.at(decision.executor).queue.push_back(&job);
        if (decision.executor == job.spec.source) {
            job.result.input_ready = engine_.now();
            job.transition<State::assigned>(State::ready);
        } else {
            job.transition<State::assigned>(State::waiting_input);
            resources_.channels.at(pair_link(job.spec.source, decision.executor))
                .queue.push_back(&job);
        }
    }

    void compute(Job& job, Satellite node) {
        auto& cpu = resources_.processors.at(node);
        if (cpu.busy_until || !job.result.input_ready || *job.result.input_ready > engine_.now()) {
            throw std::logic_error("CPU occupied or input absent");
        }
        job.transition<State::ready>(State::computing);
        job.result.compute_start = engine_.now();
        ++job.result.computations;
        job.note(engine_.now(), "Compute started");
        cpu.busy_until = engine_.now() + computation(plan_, node, job.spec);
        cpu.completion =
            engine_.schedule_at(*cpu.busy_until, Phase::completion, job.event("compute.finish"),
                                [this, &job, node](Engine&) {
                                    auto& processor = resources_.processors.at(node);
                                    job.transition<State::computing>(State::computed);
                                    job.result.compute_finish = engine_.now();
                                    job.note(engine_.now(), "Compute finished");
                                    processor.queue.pop_front();
                                    processor.busy_until.reset();
                                    job.transition<State::computed>(State::waiting_downlink);
                                    resources_.channels.at(downlink(node)).queue.push_back(&job);
                                    wake();
                                });
    }

    void start(Transfer transfer) {
        auto& channel = resources_.channels.at(transfer.link);
        auto& job = transfer.job;
        if (channel.active || channel.disruptions || transfer.attempt > max_attempts) {
            throw std::logic_error("invalid transfer admission");
        }
        if (transfer.link.second) {
            job.transition<State::waiting_input>(State::transferring_input);
        } else {
            job.transition<State::waiting_downlink>(State::downlinking);
        }
        job.note(engine_.now(), transfer.link.second ? "Input started" : "Downlink started");
        auto& seen = transfer.link.second ? job.input_started : job.down_started;
        transfer.repeat = seen;
        seen = true;
        if (++job.attempts > 1) {
            ++job.result.retries;
        }
        transfer.completion =
            engine_.schedule_at(transfer.slot.arrival, Phase::completion,
                                transfer.event(transfer.link.second ? "arrive" : "accept"),
                                [this, link = transfer.link, attempt = transfer.attempt,
                                 &job](Engine&) { complete(link, job, attempt); });
        channel.active.emplace(transfer);
    }

    void complete(Link link, Job& job, unsigned attempt) {
        auto& channel = resources_.channels.at(link);
        const auto& active = channel.active;
        if (!active || &active->job != &job || active->attempt != attempt) {
            throw std::logic_error("stale transfer completion");
        }
        auto& result = job.result;
        job.note(engine_.now(), link.second ? "Input received" : "Ground accepted");
        if (active->repeat)
            result.retransmitted_bytes += job.payload(link);
        if (link.second) {
            job.transition<State::transferring_input>(State::ready);
            result.input_ready = engine_.now();
            result.inter_satellite_bytes += job.spec.input_bytes;
        } else {
            job.transition<State::downlinking>(State::delivered);
            result.downlink_bytes += job.spec.output_bytes;
            result.delivery = engine_.now();
            result.latency = engine_.now() - job.spec.submission;
            result.deadline_met = engine_.now() <= job.spec.deadline;
            ++result.accepted_results;
        }
        if (attempt > 1) {
            ++result.successful_retries;
        }
        job.attempts = 0;
        channel.active.reset();
        channel.queue.pop_front();
        wake();
    }

    void interrupt(Link link, unsigned fault = 0) {
        auto& channel = resources_.channels.at(link);
        if (!channel.active) {
            throw std::logic_error("no active transfer to interrupt");
        }
        const auto& active = *channel.active;
        if (!engine_.cancel(active.completion)) {
            throw std::logic_error("interrupted transfer has no live completion");
        }
        auto& job = active.job;
        const auto wasted = serialized_bytes(active.slot, engine_.now(), job.payload(link));
        job.note(engine_.now(), link.second ? "Input interrupted" : "Downlink interrupted", fault);
        if (active.repeat)
            job.result.retransmitted_bytes += wasted;
        job.result.wasted_bytes += wasted;
        ++job.result.interruptions;
        const bool exhausted = active.attempt == max_attempts;
        if (link.second) {
            job.result.inter_satellite_bytes += wasted;
            job.transition<State::transferring_input>(exhausted ? State::failed
                                                                : State::waiting_input);
            if (exhausted) {
                std::erase(resources_.processors.at(job.result.decision.executor).queue, &job);
            }
        } else {
            job.result.downlink_bytes += wasted;
            job.transition<State::downlinking>(exhausted ? State::failed : State::waiting_downlink);
        }
        if (exhausted) {
            job.note(engine_.now(), "Transfer limit reached");
            if (!active_faults_.empty())
                marker(job, "exhausted");
            channel.queue.pop_front();
        }
        channel.active.reset();
        wake();
    }

    Engine& engine_;
    const Plan& plan_;
    Policy policy_;
    ContactIndex index_;
    std::vector<unsigned> active_faults_;
    std::deque<Job*> waiting_;
    Resources resources_;
    std::deque<Job*> submissions_;
    bool scheduled_{};
};
} // namespace

struct Session::Impl {
    const Scenario scenario;
    Policy policy;
    std::vector<Job> jobs;
    Engine engine;
    Experiment run;
    std::uint64_t events{};
    Time cursor;
    bool done{};

    Impl(Scenario input, Policy selected, std::ostream* journal, bool observe)
        : scenario(std::move(input)), policy(selected),
          engine(journal ? Engine{*journal} : Engine{}), run(engine, scenario.plan, policy) {
        validate(scenario);
        jobs.reserve(scenario.tasks.size());
        run.contacts(scenario.outages);
        unsigned id = 0;
        for (const auto& f : scenario.faults)
            run.schedule(f, ++id);
        for (const auto& task : scenario.tasks) {
            jobs.emplace_back(task).observe = observe;
            run.submit(jobs.back());
        }
        engine.schedule_at(scenario.plan.horizon, Phase::observation, "observe", [this](Engine&) {
            for (const auto& job : jobs)
                run.observe(job);
            engine.schedule_at(scenario.plan.horizon, Phase::observation, "finished",
                               [this](Engine&) { done = true; });
        });
    }
};

Session::Session(Scenario scenario, Policy policy, std::ostream* journal, bool observe)
    : impl_(std::make_unique<Impl>(std::move(scenario), policy, journal, observe)) {}
const Audit& Session::audit(std::size_t index) const {
    return impl_->jobs.at(index).audit;
}
Session::~Session() = default;
Time Session::now() const {
    return impl_->engine.now();
}
bool Session::finished() const {
    return impl_->done;
}
const Scenario& Session::scenario() const {
    return impl_->scenario;
}
Policy Session::policy() const {
    return impl_->policy;
}

sim::RunResult Session::advance(Time until, std::optional<std::uint64_t> budget) {
    const auto limit = std::min(until, scenario().plan.horizon);
    const auto result = impl_->engine.run_until(limit, budget);
    // A budget can split even a single timestamp. Only project across a proven idle gap.
    if (result.reason == sim::StopReason::budget || result.reason == sim::StopReason::paused)
        impl_->cursor = std::max(impl_->cursor, now());
    else
        impl_->cursor = std::max(impl_->cursor, limit);
    impl_->events += result.executed;
    if (impl_->engine.journal_failed())
        throw std::runtime_error("failed to write event journal");
    return result;
}

sim::RunResult Session::process(std::uint64_t budget) {
    return advance(scenario().plan.horizon, budget);
}

void Session::finish() {
    advance(scenario().plan.horizon);
}

Time Session::cursor() const {
    return impl_->cursor;
}

std::uint64_t Session::events() const {
    return impl_->events;
}

Inspection Session::inspect(Observation at) const {
    Inspection state;
    state.now = at == Observation::cursor ? cursor() : now();
    state.events = impl_->events;
    impl_->run.inspect(state);
    for (const auto& job : impl_->jobs) {
        if (job.result.state == State::pending)
            continue;
        auto& result = state.tasks.emplace_back(job.result);
        for (const auto& t : state.transfers) {
            if (t.task != result.id)
                continue;
            if (t.to)
                result.inter_satellite_bytes +=
                    serialized_bytes(t.slot, state.now, job.spec.input_bytes);
            else
                result.downlink_bytes += serialized_bytes(t.slot, state.now, job.spec.output_bytes);
        }
    }
    return state;
}

std::vector<Result> simulate(const Scenario& scenario, Policy policy, std::ostream* journal) {
    Session session{scenario, policy, journal};
    session.finish();
    return session.inspect().tasks;
}
} // namespace orbit::experiment
