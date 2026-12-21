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

Decision candidate(const Snapshot& view, Satellite node, Time ready, const Task& task) {
    const auto start = std::max(ready, view.cpu.at(node));
    const auto finish = start + computation(view.plan, node, task);
    return {node, ready, finish, predict_arrival(view, downlink(node), finish, task.output_bytes)};
}

bool earlier(const Decision& left, const Decision& right, Policy policy) {
    if (policy == Policy::egd && left.delivery != right.delivery) {
        return left.delivery && (!right.delivery || *left.delivery < *right.delivery);
    }
    return std::tie(left.compute_finish, left.executor) <
           std::tie(right.compute_finish, right.executor);
}
} // namespace

sim::Duration computation(const Plan& plan, Satellite node, const Task& task) {
    return rounded_duration({task.work_units, micros}, plan.compute_rate_units_per_second.at(node));
}

sim::Duration transfer_duration(const Contact& contact, std::int64_t bytes) {
    return rounded_duration({bytes, byte_scale}, contact.bitrate_bps) +
           rounded_duration({contact.distance_m, micros}, light_speed_mps);
}

std::int64_t serialized_bytes(const Slot& slot, Time stop, std::int64_t bytes) {
    const auto elapsed = stop - slot.start;
    if (elapsed >= rounded_duration({bytes, byte_scale}, slot.bitrate_bps)) {
        return bytes;
    }
    // Before serialization ends the product is strictly below the checked numerator.
    return elapsed.us() * slot.bitrate_bps / byte_scale;
}

std::optional<Slot> next_slot(const Plan& plan, Link link, Time ready, std::int64_t bytes) {
    for (const auto& contact : plan.contacts) {
        const auto& window = contact.window;
        if (window.link != link || ready >= window.end) {
            continue;
        }
        const auto start = std::max(ready, window.start);
        const auto duration = transfer_duration(contact, bytes);
        if (duration <= window.end - start) {
            return Slot{start, start + duration, contact.bitrate_bps};
        }
    }
    return std::nullopt;
}

Timestamp predict_arrival(const Snapshot& view, Link link, Time ready, std::int64_t bytes) {
    const auto available = view.links.at(link);
    if (available) {
        const auto slot = next_slot(view.plan, link, std::max(ready, *available), bytes);
        if (slot && slot->arrival <= view.plan.horizon) {
            return slot->arrival;
        }
    }
    return std::nullopt;
}

Decision choose(const Snapshot& view, const Task& task, Policy policy) {
    const auto local = candidate(view, Satellite::A, view.now, task);
    if (const auto input = predict_arrival(view, Link::AB, view.now, task.input_bytes)) {
        const auto remote = candidate(view, Satellite::B, *input, task);
        if (earlier(remote, local, policy)) {
            return remote;
        }
    }
    return local;
}
} // namespace orbit::experiment
