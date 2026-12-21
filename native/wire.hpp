#pragma once

#include "image.hpp"
#include <array>
#include <chrono>
#include <csignal>
#include <functional>
#include <stdexcept>
#include <utility>

namespace orbit::native {
using Clock = std::chrono::steady_clock;
using Deadline = Clock::time_point;
using namespace std::chrono_literals;
constexpr std::size_t frame_limit = 65536;
constexpr std::size_t header_size = 24;
constexpr int worker_socket = 3;
constexpr int injected_exit = 42;

enum class Id : std::uint8_t { a = 1, b = 2 };
enum class Type : std::uint8_t {
    hello = 1,
    welcome,
    ready,
    source,
    owned,
    receive,
    pull_input,
    input,
    received,
    execute,
    started,
    computed,
    pull_result,
    result,
    accepted,
    stop,
    stopped,
    error
};

struct Header {
    Type type;
    std::uint32_t offset{};
    std::uint64_t value{};
    std::uint32_t length{};
};
struct Frame {
    Header header;
    Bytes body;
};
using Encoded = std::array<std::uint8_t, header_size>;
Encoded encode(Id id, Header header);
Header decode(Id id, const Encoded& bytes);

struct Disconnect : std::runtime_error {
    using std::runtime_error::runtime_error;
};
struct Interrupted : std::runtime_error {
    Interrupted() : runtime_error("controller interrupted") {}
};
struct Timeout : std::runtime_error {
    Timeout() : runtime_error("native deadline expired") {}
};

struct Limit {
    Deadline end;
    const volatile std::sig_atomic_t* cancel{};
    void check() const;
    int timeout_ms(Deadline wake) const;
};

class Fd {
  public:
    explicit Fd(int fd) : fd_(fd) {}
    ~Fd();
    Fd(const Fd&) = delete;
    Fd& operator=(const Fd&) = delete;
    Fd(Fd&& other) noexcept : fd_(std::exchange(other.fd_, -1)) {}
    Fd& operator=(Fd&&) = delete;
    [[nodiscard]] int get() const {
        return fd_;
    }
    void close() noexcept;

  private:
    int fd_;
};
std::array<Fd, 2> sockets();

// Production data-plane sends re-check permission before each nonblocking write.
struct Forward {
    std::function<void()> admit;
    std::function<void(std::size_t)> record;
};

struct Traffic {
    std::size_t headers{}, sent{}, received{};
};
class Wire {
  public:
    Wire(int fd, Id id, Traffic* traffic = nullptr) : fd_(fd), id_(id), traffic_(traffic) {}
    [[nodiscard]] int fd() const {
        return fd_;
    }
    void send(Header h, Limit limit, View bytes = {}, const Forward* gate = nullptr) const;
    [[nodiscard]] Frame read(Limit limit, std::size_t cap = frame_limit) const;
    [[nodiscard]] Frame expect(Type type, Limit limit, std::size_t cap = 0) const;

  private:
    int fd_; // borrowed
    Id id_;
    Traffic* traffic_; // optional borrowed endpoint counters
};
} // namespace orbit::native
