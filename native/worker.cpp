#include "wire.hpp"

#include <algorithm>
#include <string_view>

namespace orbit::native {
namespace {
struct Shutdown : std::exception {};
struct InjectedExit : std::exception {};

Header command(const Wire& wire, Limit limit, std::size_t max_credit = 0) {
    auto f = wire.read(limit, 0);
    if (f.header.type == Type::stop)
        throw Shutdown{};
    if ((f.header.type == Type::pull_input || f.header.type == Type::pull_result) &&
        f.header.value > max_credit)
        throw std::invalid_argument("credit exceeds negotiated chunk size");
    return f.header;
}

void require_type(Type actual, Type expected) {
    if (actual != expected)
        throw std::invalid_argument("unexpected worker state");
}

void send_chunk(const Wire& wire, Limit limit, Header request, Type type, View data,
                std::size_t& offset) {
    if (request.offset != offset || request.value > data.size() - offset)
        throw std::invalid_argument("noncontiguous credit");
    const auto size = static_cast<std::uint32_t>(request.value);
    wire.send({type, request.offset, 0, size}, limit, data.subspan(offset, size));
    offset += size;
}

void execute(const Wire& wire, Limit limit, View pixels, std::size_t chunk) {
    const auto entered =
        std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch());
    wire.send({Type::started, 0, static_cast<std::uint64_t>(entered.count())}, limit);
    const auto begin = Clock::now();
    const auto result = downsample(pixels, side, side);
    const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - begin);
    wire.send({Type::computed, 0, static_cast<std::uint64_t>(elapsed.count())}, limit);
    std::size_t sent = 0;
    while (sent < result.size()) {
        const auto credit = command(wire, limit, chunk);
        require_type(credit.type, Type::pull_result);
        send_chunk(wire, limit, credit, Type::result, result, sent);
    }
    require_type(command(wire, limit).type, Type::accepted);
}

void source(const Wire& wire, Limit limit, std::size_t chunk) {
    require_type(command(wire, limit).type, Type::source);
    const auto pixels = tile();
    wire.send({Type::owned, 0, checksum(pixels)}, limit);
    std::size_t sent = 0;
    while (sent < pixels.size()) {
        const auto request = command(wire, limit, chunk);
        if (sent == 0 && request.type == Type::execute) {
            execute(wire, limit, pixels, chunk);
            return;
        }
        require_type(request.type, Type::pull_input);
        send_chunk(wire, limit, request, Type::input, pixels, sent);
    }
}

void destination(const Wire& wire, Limit limit, bool fail, std::size_t chunk) {
    const auto assignment = command(wire, limit);
    require_type(assignment.type, Type::receive);
    Bytes pixels;
    pixels.reserve(input_size);
    while (pixels.size() < input_size) {
        const auto f = wire.read(limit, chunk);
        if (f.header.type == Type::stop)
            throw Shutdown{};
        require_type(f.header.type, Type::input);
        if (f.header.offset != pixels.size())
            throw std::invalid_argument("noncontiguous input");
        pixels.insert(pixels.end(), f.body.begin(), f.body.end());
        if (fail)
            throw InjectedExit{};
        if (pixels.size() == input_size && checksum(pixels) != assignment.value)
            throw std::invalid_argument("bad input checksum");
        wire.send({Type::received, static_cast<std::uint32_t>(pixels.size())}, limit);
    }
    require_type(command(wire, limit).type, Type::execute);
    execute(wire, limit, pixels, chunk);
}

int serve(Id id, bool fail) {
    Fd endpoint{worker_socket};
    const Wire wire{endpoint.get(), id};
    const Limit limit{Clock::now() + 45s};
    try {
        wire.send({Type::hello, 0, 1}, limit);
        const auto welcome = command(wire, limit);
        require_type(welcome.type, Type::welcome);
        wire.send({Type::ready}, limit);
        if (id == Id::a)
            source(wire, limit, welcome.value);
        else
            destination(wire, limit, fail, welcome.value);
        // A second job on this one-shot worker is a protocol error.
        (void)command(wire, limit);
    } catch (const Shutdown&) {
        wire.send({Type::stopped}, limit);
        return 0;
    } catch (const InjectedExit&) {
        return injected_exit;
    } catch (const Disconnect&) {
        return 1;
    } catch (const std::exception&) {
        wire.send({Type::error, 0, 1}, limit);
    }
    return 1;
}
} // namespace
} // namespace orbit::native

int main(int argc, char** argv) {
    using namespace orbit::native;
    if (argc != 2)
        return 2;
    const std::string_view role{argv[1]};
    try {
        if (role == "A")
            return serve(Id::a, false);
        if (role == "B" || role == "B-exit")
            return serve(Id::b, role == "B-exit");
    } catch (const std::exception&) {
        return 1;
    }
    return 2;
}
