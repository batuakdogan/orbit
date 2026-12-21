#include "runtime.hpp"

#include <algorithm>
#include <stdexcept>

namespace orbit::native {
Config defaults(Demo demo) {
    Config c{demo};
    if (demo == Demo::interruption) {
        c.input = {262'144, 0, Gap{1'000'000, 3'000'000}};
    }
    if (demo == Demo::local)
        c.ground.open_us = 100'000;
    return c;
}

namespace {
void check_route(const Route& route) {
    if (route.bytes_s < 1 || route.bytes_s > 1'000'000'000 || route.open_us < 0 ||
        route.open_us > 30'000'000)
        throw std::invalid_argument("rate must be 1..1000000000 B/s and opening 0..30000 ms");
    if (route.gap &&
        (route.gap->close_us <= route.open_us || route.gap->close_us >= route.gap->reopen_us ||
         route.gap->reopen_us > 30'000'000))
        throw std::invalid_argument("require open < close < reopen <= 30000 ms");
}
} // namespace

void validate(const Config& c) {
    check_route(c.input);
    check_route(c.ground);
    if (c.chunk < 1024 || c.chunk > c.queue_bytes || c.queue_bytes > frame_limit)
        throw std::invalid_argument("require 1024 <= chunk <= queue bytes <= 65536");
    if (c.max_payload < input_size || c.max_payload > 16 * input_size)
        throw std::invalid_argument("payload cap must fit the 1 MiB tile and be at most 16 MiB");
    if (c.demo == Demo::interruption && !c.input.gap)
        throw std::invalid_argument("interruption requires an input gap");
}

Admission admission(const Route& route, std::int64_t start, std::int64_t now, std::size_t target) {
    check_route(route);
    if (start < 0 || start > now || now > 60'000'000 || target > input_size)
        throw std::invalid_argument("invalid transfer time or byte target");
    const auto first = std::max(start, route.open_us);
    if (now < first)
        return {Wait::contact, first};
    const auto service =
        (static_cast<std::int64_t>(target) * 1'000'000 + route.bytes_s - 1) / route.bytes_s;
    auto due = first + service;
    if (route.gap) {
        const auto [close, reopen] = *route.gap;
        if (now >= close && now < reopen)
            return {Wait::contact, reopen};
        if (now < close) {
            due = std::min(close, due);
        } else {
            due += std::max<std::int64_t>(0, reopen - std::max(first, close));
        }
    }
    return {now < due ? Wait::pacing : Wait::ready, due};
}
} // namespace orbit::native
