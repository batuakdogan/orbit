#include "run.hpp"

#include <emscripten/bind.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <ostream>
#include <stdexcept>
#include <utility>

namespace orbit::adapter {
namespace {
using namespace experiment;
using Json = nlohmann::json;

std::string success(const Json& value) {
    return R"({"ok":true,"result":)" + value.dump() + "}";
}

// The borrowed stream and its buffer must survive the session, including on reset.
struct Active {
    Journal journal;
    std::ostream stream{&journal};
    bool audit;
    bool feed;
    Session session;

    Active(Scenario scenario, Policy policy, bool record, bool observe)
        : audit(record), feed(observe),
          session(std::move(scenario), policy, audit || feed ? &stream : nullptr, feed) {}

    Json position() const {
        return {{"now_us", session.now().us()},
                {"cursor_us", session.cursor().us()},
                {"horizon_us", session.scenario().plan.horizon.us()},
                {"events", session.events()},
                {"finished", session.finished()}};
    }
};

const Task& specification(const Scenario& scenario, const std::string& id) {
    const auto it = std::ranges::find(scenario.tasks, id, &Task::id);
    if (it == scenario.tasks.end())
        throw std::logic_error("missing task specification");
    return *it;
}

Json transfers(const Scenario& scenario, const Inspection& view) {
    Json rows = Json::array();
    for (const auto& t : view.transfers) {
        const auto& task = specification(scenario, t.task);
        const auto bytes = t.to ? task.input_bytes : task.output_bytes;
        rows.push_back({{"task", t.task},
                        {"source", name(t.from)},
                        {"destination", t.to ? name(*t.to) : scenario.plan.station},
                        {"type", t.to ? "input" : "downlink"},
                        {"start_us", t.slot.start.us()},
                        {"arrival_us", t.slot.arrival.us()},
                        {"payload_bytes", bytes},
                        {"bitrate_bps", t.slot.bitrate_bps},
                        {"serialized_bytes", serialized_bytes(t.slot, view.now, bytes)}});
    }
    return rows;
}

Json task_detail(const Scenario& scenario, const Result& result) {
    auto row = task_report(result);
    if (result.state == State::submitted) {
        row["executor"] = nullptr;
        row["predicted_input_ready_us"] = nullptr;
        row["predicted_compute_finish_us"] = nullptr;
    }
    const auto& spec = specification(scenario, result.id);
    row["source"] = name(spec.source);
    row["destination"] = spec.destination;
    row["submission_us"] = spec.submission.us();
    row["deadline_us"] = spec.deadline.us();
    row["downlink_bytes"] = result.downlink_bytes;
    return row;
}

Json satellite(const Inspection& view, const Json& science, Satellite node) {
    const auto& queue = view.processors.at(node);
    const auto active = std::ranges::find_if(view.tasks, [node](const Result& r) {
        return r.state == State::computing && r.decision.executor == node;
    });
    const bool busy = active != view.tasks.end();
    auto row = science.at("processors").at(name(node));
    row["id"] = name(node);
    row["active_task"] = busy ? Json(active->id) : Json(nullptr);
    row["queued"] = queue.size() - static_cast<std::size_t>(busy);
    row["active_transfers"] = std::ranges::count_if(
        view.transfers, [node](const auto& t) { return t.from == node || t.to == node; });
    return row;
}

Json contacts(const Plan& plan, const Inspection& view, std::optional<Satellite> filter = {}) {
    Json rows = Json::array();
    for (const auto& w : view.visible) {
        const auto link = w.link;
        if (filter && link.first != filter && link.second != filter)
            continue;
        rows.push_back(
            {{"first", name(link.first)},
             {"second", link.second ? name(*link.second) : plan.station},
             {"type", link.second ? "pair" : "ground"},
             {"start_us", w.start.us()},
             {"end_us", w.end.us()},
             {"disrupted", std::ranges::find(view.disrupted, link) != view.disrupted.end()}});
    }
    return rows;
}

Json counts(const Scenario& scenario, const Inspection& view, const Json& science) {
    const auto failed = std::ranges::count(view.tasks, State::failed, &Result::state);
    const auto missed =
        std::ranges::count_if(view.tasks, [](const Result& r) { return r.deadline_met == false; });
    return {{"unsubmitted", scenario.tasks.size() - view.tasks.size()},
            {"pending", science.at("undelivered").get<std::int64_t>() - failed},
            {"failed", failed},
            {"deadlines_missed", missed}};
}

std::string inspect(const Active& active, std::string_view op, const std::string& id) {
    const auto& session = active.session;
    const auto& scenario = session.scenario();
    const auto view = session.inspect(Observation::cursor);
    if (op == "getTask") {
        const auto it = std::ranges::find(view.tasks, id, &Result::id);
        if (it == view.tasks.end())
            return error("UnknownTask", "id", "no submitted task with this ID");
        return success(task_detail(scenario, *it));
    }
    if (op == "getActiveTransfers")
        return success(transfers(scenario, view));

    auto science = metrics(session, Observation::cursor);
    if (op == "getMetrics") {
        if (!session.finished())
            science.update(counts(scenario, view, science));
        return success(science);
    }
    if (op == "getSatellite") {
        for (const auto& [node, queue] : view.processors) {
            if (name(node) == id) {
                auto row = satellite(view, science, node);
                row["fifo"] = queue;
                row["contacts"] = contacts(scenario.plan, view, node);
                return success(row);
            }
        }
        return error("UnknownSatellite", "id", "no satellite with this ID");
    }
    if (op != "getSnapshot")
        return error("UnknownOperation", "op", "unknown inspection operation");

    auto snapshot = active.position();
    if (!scenario.faults.empty())
        snapshot["active_faults"] = view.active_faults;
    snapshot.update(counts(scenario, view, science));
    for (const auto* field :
         {"policy", "submitted", "computed", "delivered", "on_time", "late", "undelivered"})
        snapshot[field] = science.at(field);
    for (const auto& [node, queue] : view.processors)
        snapshot["satellites"].push_back(satellite(view, science, node));
    snapshot["contacts"] = contacts(scenario.plan, view);
    snapshot["transfers"] = transfers(scenario, view);
    snapshot["station"] = {{"id", scenario.plan.station},
                           {"accepted", science.at("delivered")},
                           {"on_time", science.at("on_time")}};
    return success(snapshot);
}

Json stamp(Timestamp t) {
    return t ? Json(t->us()) : Json(nullptr);
}

// Serialize one observed task at a time. Never build a DOM containing both
// policies' candidate matrices in the WebAssembly heap.
std::string study(const Session& session) {
    auto view = session.inspect(Observation::cursor);
    const auto& specs = session.scenario().tasks;
    std::map<std::string, std::size_t> indices;
    for (std::size_t i = 0; i < specs.size(); ++i)
        indices.emplace(specs[i].id, i);
    std::string body = R"({"tasks":[)";
    bool first = true;
    for (const auto& result : view.tasks) {
        if (!first)
            body += ',';
        first = false;
        const auto i = indices.at(result.id);
        const auto& spec = specs[i];
        const auto& audit = session.audit(i);
        auto row = task_report(result);
        if (result.decision.executor == Satellite::unassigned) {
            row["predicted_input_ready_us"] = nullptr;
            row["predicted_compute_finish_us"] = nullptr;
        }
        row["executor"] = result.decision.executor == Satellite::unassigned
                              ? Json(nullptr)
                              : Json(name(result.decision.executor));
        row.update(Json{{"source", name(spec.source)},
                        {"destination", spec.destination},
                        {"profile", spec.profile},
                        {"submission_us", spec.submission.us()},
                        {"deadline_us", spec.deadline.us()},
                        {"work_units", spec.work_units},
                        {"input_bytes", spec.input_bytes},
                        {"output_bytes", spec.output_bytes},
                        {"downlink_bytes", result.downlink_bytes},
                        {"retransmitted_bytes", result.retransmitted_bytes},
                        {"assignments", result.assignments}});
        row["history"] = Json::array();
        for (const auto& m : audit.history)
            row["history"].push_back(
                {{"at", m.at.us()},
                 {"action", m.action},
                 {"executor",
                  m.executor == Satellite::unassigned ? Json(nullptr) : Json(name(m.executor))},
                 {"attempt", m.attempt},
                 {"fault", m.fault}});
        row["decisions"] = Json::array();
        for (const auto& d : audit.decisions) {
            Json alternatives = Json::array();
            for (const auto& p : d.candidates)
                alternatives.push_back({{"node", name(p.node)},
                                        {"cpu", p.cpu.us()},
                                        {"input", stamp(p.input)},
                                        {"start", stamp(p.start)},
                                        {"finish", stamp(p.finish)},
                                        {"ground", stamp(p.ground)},
                                        {"delivery", stamp(p.delivery)},
                                        {"reason", p.reason}});
            row["decisions"].push_back({{"at", d.at.us()},
                                        {"executor", name(d.executor)},
                                        {"candidates", std::move(alternatives)}});
        }
        body += row.dump();
    }
    return body + R"(],"metrics":)" + metrics(session, Observation::cursor).dump() + "}";
}

std::string compare(const Scenario& scenario) {
    Session a(scenario, Policy::ecf, nullptr, true), b(scenario, Policy::egd, nullptr, true);
    a.finish();
    b.finish();
    auto body = R"({"ok":true,"result":{"ecf":)" + study(a);
    body += R"(,"egd":)" + study(b);
    body += R"(,"matched":)" + paired(a, b).dump();
    if (!scenario.faults.empty()) {
        auto nominal = scenario;
        nominal.faults.clear();
        Json reference;
        for (const auto policy : {Policy::ecf, Policy::egd}) {
            Session session(nominal, policy);
            session.finish();
            reference[std::string{name(policy)}] = metrics(session);
        }
        body += R"(,"nominal":)" + reference.dump();
    }
    return body + "}}";
}

struct Documents {
    std::string input, config, workload, policy, faults;
    bool audit{};
};

struct Advance {
    std::int64_t until{};
    double budget{};
};

// One owning Embind object per runtime. Load and reset commit only after construction.
class Interactive {
  public:
    std::string load(const Documents& docs) {
        return prepare_session(docs, false);
    }
    std::string load_with_feed(const Documents& docs) {
        return prepare_session(docs, true);
    }

  private:
    std::string prepare_session(const Documents& docs, bool feed) {
        const auto& [input, config, workload, policy, faults, audit] = docs;
        Request request{input, {}, {}, policy, audit};
        request.faults = faults;
        if (!config.empty())
            request.configuration = config;
        if (!workload.empty())
            request.workload = workload;
        if (input.size() > (config.empty() ? 262144U : 1048576U) || config.size() > 65536 ||
            workload.size() > 1048576 || (!workload.empty() && config.empty()))
            return error("limit", "input", "invalid document size or combination");
        return run(request, [this, audit, feed](Scenario scenario, Policy selected) {
            if (scenario.plan.station.size() > 128 ||
                std::ranges::any_of(scenario.tasks,
                                    [](const Task& t) { return t.id.size() > 128; }))
                return error("limit", "id", "interactive IDs support up to 128 bytes");
            return replace(std::move(scenario), selected, audit, feed);
        });
    }

  public:
    std::string advance(Advance request) {
        const auto [until, budget] = request;
        if (!active_ || active_->session.finished())
            return error("InvalidRuntimeState", "advance", "expected an unfinished experiment");
        if (until < active_->session.cursor().us() ||
            until > active_->session.scenario().plan.horizon.us())
            return error("InvalidTimestamp", "until", "expected cursor through horizon");
        if (!(budget >= 1 && budget <= 256 && std::floor(budget) == budget))
            return error("InvalidPayload", "budget", "expected 1 to 256 events");
        try {
            const auto offset = active_->journal.bytes.size();
            const auto step =
                active_->session.advance(Time::from_us(until), static_cast<std::uint64_t>(budget));
            auto position = active_->position();
            // A turn dispatches at most 256 events. Only explicit audit retains prior bytes.
            if (active_->feed) {
                position["records"] = active_->journal.bytes.substr(offset);
                if (!active_->audit)
                    active_->journal.bytes.clear();
            }
            position["more"] = step.reason == sim::StopReason::budget;
            return success(position);
        } catch (const std::exception& e) {
            active_.reset(); // A throwing callback may have partially changed the model.
            return error("InternalSimulationError", "advance", e.what());
        }
    }

    std::string query(const std::string& op, const std::string& id) {
        if (!active_)
            return error("InvalidRuntimeState", "experiment", "load an experiment first");
        try {
            const auto& session = active_->session;
            if (op == "reset")
                return replace(session.scenario(), session.policy(), active_->audit, active_->feed);
            if (op == "getStudy" && active_->feed)
                return R"({"ok":true,"result":)" + study(session) + "}";
            if (op == "getComparison")
                return compare(session.scenario());
            if (op == "getWorkload")
                return success(workload_json(session.scenario(), std::stoull(id)));
            if (op == "getReport") {
                if (!session.finished())
                    return error("InvalidRuntimeState", "report", "finish the experiment first");
                auto result = report(session);
                if (active_->audit)
                    result["journal"] = active_->journal.bytes;
                return success(result);
            }
            return inspect(*active_, op, id);
        } catch (const std::exception& e) {
            return error("InternalSimulationError", "inspection", e.what());
        }
    }

  private:
    std::unique_ptr<Active> active_;

    std::string replace(Scenario scenario, Policy policy, bool audit, bool feed) {
        auto next = std::make_unique<Active>(std::move(scenario), policy, audit, feed);
        auto initial = next->position();
        if (feed) {
            // Worker-private lookup for enriching journal records, never part of client state.
            auto& subjects = initial["subjects"] = Json::array();
            for (const auto& task : next->session.scenario().tasks) {
                subjects.push_back({task.id, name(task.source), task.destination, task.input_bytes,
                                    task.output_bytes, task.deadline.us()});
            }
        }
        auto response = success(initial);
        active_ = std::move(next);
        return response;
    }
};
} // namespace

EMSCRIPTEN_BINDINGS(orbit_interactive) {
    emscripten::value_object<Documents>("Documents")
        .field("input", &Documents::input)
        .field("config", &Documents::config)
        .field("workload", &Documents::workload)
        .field("policy", &Documents::policy)
        .field("faults", &Documents::faults)
        .field("audit", &Documents::audit);
    emscripten::value_object<Advance>("Advance")
        .field("until", &Advance::until)
        .field("budget", &Advance::budget);
    emscripten::class_<Interactive>("Interactive")
        .constructor<>()
        .function("load", &Interactive::load)
        .function("loadWithFeed", &Interactive::load_with_feed)
        .function("advance", &Interactive::advance)
        .function("query", &Interactive::query);
}
} // namespace orbit::adapter
