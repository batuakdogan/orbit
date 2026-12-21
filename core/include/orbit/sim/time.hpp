#pragma once

#include <compare>
#include <concepts>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <utility>

namespace orbit::sim {

class Duration {
  public:
    constexpr Duration() = default;

    static constexpr Duration from_us(std::integral auto value) {
        if (!std::in_range<std::int64_t>(value)) {
            throw std::overflow_error("microseconds exceed the simulation range");
        }
        return Duration{static_cast<std::int64_t>(value)};
    }

    [[nodiscard]] constexpr std::int64_t us() const noexcept {
        return ticks_;
    }

    auto operator<=>(const Duration&) const = default;

    friend constexpr Duration operator+(Duration left, Duration right) {
        if (right.ticks_ > std::numeric_limits<std::int64_t>::max() - left.ticks_) {
            throw std::overflow_error("simulation time overflow");
        }
        return Duration{left.ticks_ + right.ticks_};
    }

    friend constexpr Duration operator-(Duration left, Duration right) {
        // Both operands are in [0, INT64_MAX], so the signed difference fits.
        return Duration{left.ticks_ - right.ticks_};
    }

  private:
    explicit constexpr Duration(std::int64_t ticks) : ticks_{ticks} {
        if (ticks < 0) {
            throw std::invalid_argument("simulation microseconds must be nonnegative");
        }
    }

    std::int64_t ticks_{};
};

class Time {
  public:
    constexpr Time() = default;

    static constexpr Time from_us(std::integral auto value) {
        return Time{Duration::from_us(value)};
    }

    [[nodiscard]] constexpr std::int64_t us() const noexcept {
        return elapsed_.us();
    }

    auto operator<=>(const Time&) const = default;

    friend constexpr Time operator+(Time start, Duration interval) {
        return Time{start.elapsed_ + interval};
    }

    friend constexpr Duration operator-(Time end, Time start) {
        return end.elapsed_ - start.elapsed_;
    }

  private:
    explicit constexpr Time(Duration elapsed) : elapsed_{elapsed} {}

    Duration elapsed_{};
};

} // namespace orbit::sim
