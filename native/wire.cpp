#include "wire.hpp"

#include <algorithm>
#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <ranges>
#include <sys/socket.h>
#include <system_error>
#include <unistd.h>

namespace orbit::native {
namespace {
[[noreturn]] void system_failure(const char* operation) {
    throw std::system_error(errno, std::generic_category(), operation);
}
void put(std::span<std::uint8_t> bytes, std::uint64_t n) {
    for (auto& b : std::views::reverse(bytes)) {
        b = static_cast<std::uint8_t>(n & 255U);
        n >>= 8U;
    }
}
std::uint64_t get(View bytes) {
    std::uint64_t value = 0;
    for (auto b : bytes)
        value = (value << 8U) | b;
    return value;
}

std::uint8_t leg(Type type) {
    if (type >= Type::pull_input && type <= Type::received)
        return 1;
    if (type >= Type::pull_result && type <= Type::accepted)
        return 2;
    return 0;
}
void validate(Id id, Header h) {
    const auto t = h.type;
    if ((id != Id::a && id != Id::b && id != Id::c) || t < Type::hello || t > Type::replay)
        throw std::invalid_argument("unknown worker or message type");
    const bool body = t == Type::input || t == Type::result;
    const bool credit = t == Type::pull_input || t == Type::pull_result;
    const auto size = leg(t) == 1 ? input_size : output_size;
    if (h.length > frame_limit || body != (h.length != 0) ||
        (credit && (h.value == 0 || h.value > frame_limit)) ||
        ((body || credit) &&
         (h.offset >= size || (credit ? h.value : h.length) > size - h.offset)) ||
        (t == Type::received && (h.offset == 0 || h.offset > input_size)) ||
        (!body && !credit && t != Type::received && h.offset != 0))
        throw std::invalid_argument("invalid frame length, credit or offset");
    if (t == Type::hello || t == Type::error) {
        if (h.value != 1)
            throw std::invalid_argument("unknown workload or error code");
    } else if (t == Type::welcome) {
        if (!h.value || h.value > frame_limit)
            throw std::invalid_argument("invalid negotiated chunk size");
    } else if (t == Type::owned || t == Type::receive) {
        if (h.value > UINT32_MAX)
            throw std::invalid_argument("invalid tile checksum");
    } else if (t == Type::assign) {
        if (h.value == 0 || h.value > 255)
            throw std::invalid_argument("invalid attempt");
    } else if (t == Type::execute) {
        if (h.value > 1)
            throw std::invalid_argument("unsupported execution mode");
    } else if (t == Type::checkpoint) {
        if (h.value > UINT32_MAX)
            throw std::invalid_argument("invalid checkpoint");
    } else if (!credit && t != Type::started && t != Type::computed && h.value != 0)
        throw std::invalid_argument("unexpected control value");
}

void wait_for(int fd, short events, Limit limit) {
    const auto since = Clock::now();
    pollfd p{fd, events, 0};
    for (;;) {
        limit.check();
        const auto rc = ::poll(&p, 1, limit.timeout_ms(limit.end));
        if (rc > 0) {
            if (static_cast<unsigned>(p.revents) & POLLNVAL)
                throw std::runtime_error("invalid socket");
            return; // recv/send resolves buffered data, hangup or error
        }
        if (rc < 0 && errno != EINTR)
            system_failure("poll");
        if (limit.monitor)
            limit.monitor->pending(fd, since);
    }
}
void transmit(int fd, View remaining, Limit limit, const Forward* gate) {
#ifdef __APPLE__
    constexpr int flags = 0; // SO_NOSIGPIPE set on both endpoints
#else
    constexpr int flags = MSG_NOSIGNAL;
#endif
    while (!remaining.empty()) {
        limit.check();
        if (gate)
            gate->admit();
        const auto n = ::send(fd, remaining.data(), remaining.size(), flags);
        if (n > 0) {
            const auto sent = static_cast<std::size_t>(n);
            if (gate)
                gate->record(sent);
            remaining = remaining.subspan(sent);
        } else if (n == 0 || errno == EPIPE || errno == ECONNRESET) {
            if (limit.monitor)
                limit.monitor->disconnected(fd);
            throw Disconnect("worker disconnected during write");
        } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
            wait_for(fd, POLLOUT, limit);
        } else if (errno != EINTR)
            system_failure("send");
    }
}
void receive(int fd, std::span<std::uint8_t> remaining, Limit limit, bool body) {
    bool partial = body;
    while (!remaining.empty()) {
        limit.check();
        const auto n = ::recv(fd, remaining.data(), remaining.size(), 0);
        if (n > 0) {
            partial = true;
            remaining = remaining.subspan(static_cast<std::size_t>(n));
        } else if (n == 0 || errno == ECONNRESET) {
            if (limit.monitor)
                limit.monitor->disconnected(fd);
            if (partial)
                throw std::runtime_error("truncated IPC frame");
            throw Disconnect("IPC peer closed");
        } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
            wait_for(fd, POLLIN, limit);
        } else if (errno != EINTR)
            system_failure("recv");
    }
}
} // namespace

Encoded encode(Id id, Header h, Session session) {
    if (!session.attempt ||
        (!session.incarnation && (id == Id::c || h.type > Type::error || session.attempt != 1 ||
                                  (h.type == Type::execute && h.value))))
        throw std::invalid_argument("invalid protocol session");
    validate(id, h);
    const std::uint8_t task = (h.type >= Type::source && h.type <= Type::accepted) ||
                                      h.type == Type::bound || h.type == Type::replay ||
                                      h.type == Type::checkpoint
                                  ? 1
                                  : 0;
    Encoded data{
        'O',  'R',  1,          static_cast<std::uint8_t>(h.type), static_cast<std::uint8_t>(id),
        task, task, leg(h.type)};
    if (session.incarnation) {
        data[1] = session.incarnation;
        data[2] = 2;
        data[6] = task ? session.attempt : 0;
    }
    std::span fields{data};
    put(fields.subspan<8, 4>(), h.offset);
    put(fields.subspan<12, 4>(), h.length);
    put(fields.subspan<16, 8>(), h.value);
    return data;
}
Header decode(Id id, const Encoded& bytes, Session session) {
    const View data = bytes;
    const Header h{static_cast<Type>(bytes[3]), static_cast<std::uint32_t>(get(data.subspan(8, 4))),
                   get(data.subspan(16, 8)), static_cast<std::uint32_t>(get(data.subspan(12, 4)))};
    if (encode(id, h, session) != bytes)
        throw std::invalid_argument("bad protocol magic, version or identifiers");
    return h;
}

void Limit::check() const {
    if (cancel && *cancel)
        throw Interrupted{};
    if (Clock::now() >= end)
        throw Timeout{};
}
int Limit::timeout_ms(Deadline wake) const {
    const auto remaining =
        std::chrono::ceil<std::chrono::milliseconds>(std::min(wake, end) - Clock::now());
    return static_cast<int>(std::clamp(remaining, 0ms, 50ms).count());
}

Fd::~Fd() {
    close();
}
void Fd::close() noexcept {
    if (fd_ >= 0)
        ::close(std::exchange(fd_, -1));
}

std::array<Fd, 2> sockets() {
    int pair[2];
    if (::socketpair(AF_UNIX, SOCK_STREAM, 0, pair) < 0)
        system_failure("socketpair");
    std::array endpoints{Fd{pair[0]}, Fd{pair[1]}};
    for (const auto fd : pair) {
        if (fcntl(fd, F_SETFD, FD_CLOEXEC) < 0 || fcntl(fd, F_SETFL, O_NONBLOCK) < 0)
            system_failure("fcntl");
#ifdef __APPLE__
        const int one = 1;
        if (setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one)) < 0)
            system_failure("SO_NOSIGPIPE");
#endif
    }
    return endpoints;
}

void Wire::send(Header h, Limit limit, View bytes, const Forward* gate) const {
    if (bytes.size() != h.length)
        throw std::invalid_argument("inconsistent IPC payload length");
    transmit(fd_, encode(id_, h, session), limit, nullptr);
    transmit(fd_, bytes, limit, gate);
    if (traffic_) {
        traffic_->headers += header_size;
        traffic_->sent += bytes.size();
    }
}
Frame Wire::read(Limit limit, std::size_t cap) const {
    Encoded bytes{};
    receive(fd_, bytes, limit, false);
    const auto h = decode(id_, bytes, session);
    if (h.length > cap)
        throw std::invalid_argument("frame exceeds receiver credit");
    Frame f{h, Bytes(h.length)};
    receive(fd_, f.body, limit, true);
    if (limit.monitor)
        limit.monitor->progress(fd_, h.type);
    if (traffic_) {
        traffic_->headers += header_size;
        traffic_->received += f.body.size();
    }
    return f;
}
Frame Wire::expect(Type expected, Limit limit, std::size_t cap) const {
    auto f = read(limit, cap);
    // An idle probe may precede this request on the same ordered connection.
    // The supervisor validates and consumes that single outstanding heartbeat.
    if (limit.monitor && f.header.type == Type::pong && expected != Type::pong)
        f = read(limit, cap);
    if (f.header.type == Type::error)
        throw std::runtime_error("worker reported protocol or execution error");
    if (f.header.type != expected)
        throw std::invalid_argument("unexpected IPC message sequence");
    return f;
}
} // namespace orbit::native
