#include "orbit/orbital.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <limits>
#include <stdexcept>

namespace orbit::experiment {
namespace {
using Json = nlohmann::json;
using Samples = std::vector<std::int64_t>;

void add(std::int64_t& total, std::int64_t delta) {
    if (delta < 0 || total > std::numeric_limits<std::int64_t>::max() - delta)
        throw std::overflow_error("metric outside signed 64-bit range");
    total += delta;
}

Json ratio(std::int64_t n, std::int64_t d) {
    if (!d)
        return nullptr;
    return static_cast<double>(n) / static_cast<double>(d);
}

Json distribution(Samples& samples) {
    std::ranges::sort(samples);
    const auto n = samples.size();
    Json result{
        {"n", n}, {"mean", nullptr}, {"median", nullptr}, {"p95", nullptr}, {"p99", nullptr}};
    if (n) {
        double sum = 0;
        for (auto x : samples)
            sum += static_cast<double>(x);
        result["mean"] = sum / static_cast<double>(n);
        result["median"] =
            (static_cast<double>(samples[(n - 1) / 2]) + static_cast<double>(samples[n / 2])) / 2;
        result["p95"] = samples[(95 * n - 1) / 100];
        result["p99"] = samples[(99 * n - 1) / 100];
    }
    return result;
}

Json micros(const auto& value) {
    return value ? Json(value->us()) : Json(nullptr);
}

} // namespace

Json task_report(const Result& task) {
    return {{"id", task.id},
            {"executor", name(task.decision.executor)},
            {"predicted_input_ready_us", task.decision.input_ready.us()},
            {"predicted_compute_finish_us", task.decision.compute_finish.us()},
            {"predicted_delivery_us", micros(task.decision.delivery)},
            {"input_ready_us", micros(task.input_ready)},
            {"compute_start_us", micros(task.compute_start)},
            {"compute_finish_us", micros(task.compute_finish)},
            {"delivery_us", micros(task.delivery)},
            {"latency_us", micros(task.latency)},
            {"deadline", !task.deadline_met ? "pending" : (*task.deadline_met ? "met" : "missed")},
            {"inter_satellite_bytes", task.inter_satellite_bytes},
            {"wasted_bytes", task.wasted_bytes},
            {"computations", task.computations},
            {"interruptions", task.interruptions},
            {"retries", task.retries},
            {"successful_retries", task.successful_retries},
            {"accepted_results", task.accepted_results},
            {"status", name(task.state)}};
}

Json metrics(const Session& session, Observation at) {
    const auto state = session.inspect(at);
    const auto& scenario = session.scenario();
    std::map<std::string, const Task*> specs;
    for (const auto& t : scenario.tasks)
        specs.emplace(t.id, &t);
    std::map<Satellite, std::int64_t> busy;
    std::int64_t computed = 0, on_time = 0, remote = 0, local = 0, offloaded = 0;
    std::int64_t pair_bytes = 0, ground_bytes = 0, wasted = 0, interruptions = 0, retries = 0;
    Samples latency, waiting;
    Json states = Json::object();
    std::map<State, std::size_t> counts;
    for (const auto& r : state.tasks) {
        ++counts[r.state];
        const auto& spec = *specs.at(r.id);
        for (const auto& [node, spent] : r.cancelled_cpu_us)
            add(busy[node], spent);
        const auto executor = r.decision.executor;
        const bool away = executor != spec.source;
        offloaded += away && r.state != State::submitted;
        if (const auto start = r.compute_start) {
            const auto ready = r.input_ready;
            if (!ready)
                throw std::logic_error("computation without input");
            if (away)
                ++remote;
            else
                ++local;
            waiting.push_back((*start - *ready).us());
            add(busy[executor], (r.compute_finish.value_or(state.now) - *start).us());
        }
        computed += r.compute_finish.has_value();
        if (const auto accepted = r.delivery) {
            latency.push_back((*accepted - spec.submission).us());
            on_time += *accepted <= spec.deadline;
        }
        add(pair_bytes, r.inter_satellite_bytes);
        add(ground_bytes, r.downlink_bytes);
        add(wasted, r.wasted_bytes);
        add(interruptions, r.interruptions);
        add(retries, r.retries);
    }
    for (const auto& [status, count] : counts)
        states[std::string{name(status)}] = count;
    Json processors = Json::object();
    for (const auto& [node, rate] : scenario.plan.compute_rate_units_per_second) {
        processors[name(node)] = {{"busy_us", busy[node]},
                                  {"utilization", ratio(busy[node], state.now.us())}};
    }
    const auto submitted = static_cast<std::int64_t>(state.tasks.size());
    const auto delivered = static_cast<std::int64_t>(latency.size());
    return {{"policy", name(session.policy())},
            {"now_us", state.now.us()},
            {"finished", session.finished()},
            {"submitted", submitted},
            {"computed", computed},
            {"delivered", delivered},
            {"on_time", on_time},
            {"late", delivered - on_time},
            {"undelivered", submitted - delivered},
            {"deadline_success", ratio(on_time, submitted)},
            {"latency_us", distribution(latency)},
            {"inter_satellite_bytes", pair_bytes},
            {"downlink_bytes", ground_bytes},
            {"wasted_bytes", wasted},
            {"interruptions", interruptions},
            {"retries", retries},
            {"offloaded", offloaded},
            {"offloading_rate", ratio(offloaded, submitted)},
            {"local_started", local},
            {"remote_started", remote},
            {"cpu_wait_us", distribution(waiting)},
            {"processors", processors},
            {"events", state.events},
            {"states", states}};
}

Json paired(const Session& ecf, const Session& egd) {
    if (!ecf.finished() || !egd.finished() || ecf.policy() != Policy::ecf ||
        egd.policy() != Policy::egd || ecf.scenario().tasks != egd.scenario().tasks ||
        ecf.scenario().plan != egd.scenario().plan ||
        ecf.scenario().faults != egd.scenario().faults ||
        ecf.scenario().outages != egd.scenario().outages)
        throw std::invalid_argument("paired metrics require completed ECF and EGD runs with "
                                    "identical tasks, plans and outages");
    const auto a = ecf.inspect(), b = egd.inspect();
    Samples left, right, delta;
    std::size_t only_a = 0, only_b = 0, neither = 0, earlier = 0, later = 0;
    std::size_t gained = 0, lost = 0;
    for (std::size_t i = 0; i < a.tasks.size(); ++i) {
        const bool met_a = a.tasks.at(i).deadline_met.value_or(false);
        const bool met_b = b.tasks.at(i).deadline_met.value_or(false);
        gained += met_b && !met_a;
        lost += met_a && !met_b;
        const auto x = a.tasks[i].latency, y = b.tasks.at(i).latency;
        if (x && y) {
            left.push_back(x->us());
            right.push_back(y->us());
            delta.push_back(y->us() - x->us());
            earlier += y < x;
            later += y > x;
        } else if (x)
            ++only_a;
        else if (y)
            ++only_b;
        else
            ++neither;
    }
    return {{"both", delta.size()},
            {"only_ecf", only_a},
            {"only_egd", only_b},
            {"neither", neither},
            {"egd_earlier", earlier},
            {"egd_later", later},
            {"on_time_only_egd", gained},
            {"on_time_only_ecf", lost},
            {"equal", delta.size() - earlier - later},
            {"matched_ecf_us", distribution(left)},
            {"matched_egd_us", distribution(right)},
            {"matched_egd_minus_ecf_us", distribution(delta)}};
}
} // namespace orbit::experiment
