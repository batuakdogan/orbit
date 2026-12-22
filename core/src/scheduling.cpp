#include "scheduling.hpp"

#include <algorithm>
#include <limits>
#include <stdexcept>
#include <tuple>

namespace orbit::experiment {
namespace {
constexpr std::int64_t micros = 1'000'000;
constexpr std::int64_t byte_scale = 8 * micros;
constexpr std::int64_t light_speed_mps = 299'792'458;

struct Quantity {
    std::int64_t amount;
    std::int64_t scale;
};

sim::Duration rounded_duration(Quantity quantity, std::int64_t rate) {
    const auto [amount, scale] = quantity;
    if (amount < 0 || rate <= 0) {
        throw std::invalid_argument("negative quantity or nonpositive rate");
    }
    if (amount > std::numeric_limits<std::int64_t>::max() / scale) {
        throw std::overflow_error("duration numerator exceeds signed 64-bit range");
    }
    const auto numerator = amount * scale;
    return sim::Duration::from_us(numerator / rate + (numerator % rate != 0));
}

bool earlier(const Decision& left, const Decision& right, Policy policy) {
    if (policy == Policy::egd && left.delivery != right.delivery) {
        return left.delivery && (!right.delivery || *left.delivery < *right.delivery);
    }
    return std::tie(left.compute_finish, left.executor) <
           std::tie(right.compute_finish, right.executor);
}
// Imported samples span at most 120 s and 10^10 m. The signed product fits int64.
// C++ truncation already rounds a negative quotient toward positive infinity.
std::int64_t distance(const Contact& contact, Time start) {
    if (contact.samples.empty())
        return contact.distance_m;
    const auto& samples = contact.samples;
    const auto right = std::ranges::upper_bound(samples, start, {}, &RangeSample::at);
    if (right == samples.begin() || right == samples.end()) {
        throw std::out_of_range("range outside half-open contact");
    }
    const auto& left = *std::prev(right);
    const auto elapsed = (start - left.at).us();
    const auto span = (right->at - left.at).us();
    const auto product = (right->meters - left.meters) * elapsed;
    return left.meters + product / span + (product % span > 0);
}

sim::Duration duration_at_rate(const Contact& contact, Time start, std::int64_t bytes,
                               std::int64_t rate) {
    return rounded_duration({bytes, byte_scale}, rate) +
           rounded_duration({distance(contact, start), micros}, light_speed_mps);
}

auto first_unclosed(const std::vector<Contact>& list, Time when) {
    return std::ranges::upper_bound(list, when, {}, [](const Contact& c) { return c.window.end; });
}
} // namespace

sim::Duration computation(const Plan& plan, Satellite node, const Task& task) {
    return rounded_duration({task.work_units, micros}, plan.compute_rate_units_per_second.at(node));
}

sim::Duration transfer_duration(const Contact& contact, Time start, std::int64_t bytes) {
    return duration_at_rate(contact, start, bytes, contact.bitrate_bps);
}

std::int64_t serialized_bytes(const Slot& slot, Time stop, std::int64_t bytes) {
    const auto elapsed = stop - slot.start;
    if (elapsed >= rounded_duration({bytes, byte_scale}, slot.bitrate_bps)) {
        return bytes;
    }
    // Before serialization ends the product is strictly below the checked numerator.
    return elapsed.us() * slot.bitrate_bps / byte_scale;
}

ContactIndex::ContactIndex(const std::vector<Contact>& contacts) {
    for (const auto& contact : contacts) {
        const auto& w = contact.window;
        if (w.link.second && w.link.first >= *w.link.second) {
            throw std::invalid_argument("a shared pair needs two distinct IDs in ascending order");
        }
        auto& list = links_[w.link];
        if (w.start >= w.end || (!list.empty() && list.back().window.end > w.start) ||
            contact.bitrate_bps <= 0 || contact.distance_m < 0) {
            throw std::invalid_argument("invalid, overlapping or unordered contact");
        }
        const auto& samples = contact.samples;
        if (!samples.empty()) {
            if (samples.front().at != w.start || samples.back().at != w.end) {
                throw std::invalid_argument("missing contact endpoint sample");
            }
            for (std::size_t i = 0; i < samples.size(); ++i) {
                if (samples[i].meters <= 0 || samples[i].meters > 10'000'000'000) {
                    throw std::invalid_argument("invalid range in meters");
                }
                if (i == 0)
                    continue;
                const auto span = (samples[i].at - samples[i - 1].at).us();
                // Even after meter rounding, arrival must never get earlier by waiting.
                if (span == 0 || span > 120'000'000 ||
                    samples[i - 1].meters - samples[i].meters > 299 * span) {
                    throw std::invalid_argument("invalid range spacing or approach speed");
                }
            }
        }
        list.push_back(contact);
    }
}

const Contact* ContactIndex::find(Link link, Time when) const {
    const auto it = links_.find(link);
    if (it == links_.end())
        return nullptr;
    const auto next = first_unclosed(it->second, when);
    return next == it->second.end() ? nullptr : &*next;
}

std::optional<Interval> ContactIndex::current_or_next(Link link, Time when) const {
    if (const auto* c = find(link, when))
        return c->window;
    return std::nullopt;
}

std::optional<std::int64_t> ContactIndex::range_m(Link link, Time when) const {
    if (const auto* c = find(link, when); c && c->window.start <= when)
        return distance(*c, when);
    return std::nullopt;
}

std::vector<Satellite> ContactIndex::neighbors(Satellite node, Time when) const {
    std::vector<Satellite> result;
    for (const auto& [link, list] : links_) {
        if (!link.second || (link.first != node && *link.second != node))
            continue;
        const auto next = first_unclosed(list, when);
        if (next != list.end() && next->window.start <= when)
            result.push_back(link.first == node ? *link.second : link.first);
    }
    return result;
}

void ContactIndex::cap(Link link, std::int64_t rate) {
    if (rate)
        caps_[link] = rate;
    else
        caps_.erase(link);
}

std::optional<Slot> ContactIndex::next_slot(Link link, Time ready, std::int64_t bytes) const {
    if (bytes <= 0)
        throw std::invalid_argument("expected positive payload bytes");
    const auto it = links_.find(link);
    if (it == links_.end())
        return std::nullopt;
    const auto& list = it->second;
    for (auto c = first_unclosed(list, ready); c != list.end(); ++c) {
        const auto start = std::max(ready, c->window.start);
        const auto rate =
            caps_.contains(link) ? std::min(caps_.at(link), c->bitrate_bps) : c->bitrate_bps;
        const auto duration = duration_at_rate(*c, start, bytes, rate);
        if (duration <= c->window.end - start)
            return Slot{start, start + duration, rate};
    }
    return std::nullopt;
}

Timestamp predict_arrival(const Snapshot& view, Link link, Time ready, std::int64_t bytes) {
    if (!view.links.contains(link))
        return std::nullopt;
    const auto available = view.links.at(link);
    if (available) {
        const auto slot = view.index.next_slot(link, std::max(ready, *available), bytes);
        if (slot && slot->arrival <= view.plan.horizon) {
            return slot->arrival;
        }
    }
    return std::nullopt;
}

std::optional<Decision> choose(const Snapshot& view, const Task& task, Policy policy,
                               std::vector<Projection>* audit) {
    std::optional<Decision> best;
    for (const auto& [node, release] : view.cpu) {
        Projection p{node, release, {}, {}, {}, {}, {}, {}};
        const auto input = node == task.source ? Timestamp{view.now}
                                               : predict_arrival(view, pair_link(task.source, node),
                                                                 view.now, task.input_bytes);
        p.input = input;
        if (view.unavailable.contains(node))
            p.reason = "Processor unavailable";
        else if (!input)
            p.reason = "No feasible input";
        else {
            p.start = std::max(*input, release);
            p.finish = *p.start + computation(view.plan, node, task);
            const auto link = downlink(node);
            if (const auto free = view.links.at(link)) {
                const auto slot =
                    view.index.next_slot(link, std::max(*free, *p.finish), task.output_bytes);
                if (slot && slot->arrival <= view.plan.horizon) {
                    p.ground = slot->start;
                    p.delivery = slot->arrival;
                }
            }
            const Decision option{node, *input, *p.finish, p.delivery};
            if (!best || earlier(option, *best, policy))
                best = option;
        }
        if (audit)
            audit->push_back(std::move(p));
    }
    return best;
}
} // namespace orbit::experiment
