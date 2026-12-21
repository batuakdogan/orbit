#pragma once
#include "wire.hpp"

#include <nlohmann/json_fwd.hpp>
#include <optional>
#include <string>
#include <string_view>

namespace orbit::native {
enum class Demo : std::uint8_t { local, offload, interruption, worker_exit };

struct Gap {
    std::int64_t close_us, reopen_us;
};
struct Route {
    std::int64_t bytes_s;
    std::int64_t open_us{};
    std::optional<Gap> gap{};
};
struct Config {
    Demo demo;
    Route input{4'194'304};
    Route ground{1'048'576};
    std::size_t chunk = 16'384;
    std::size_t max_payload = input_size;
    std::size_t queue_bytes = frame_limit;
};

Config defaults(Demo demo);
void validate(const Config& config);
enum class Wait : std::uint8_t { contact, pacing, ready };
struct Admission {
    Wait reason;
    std::int64_t wake_us;
};
// All offsets use the task assignment as origin. Validated route and cumulative
// byte target allow testing this calculation without sockets or a running clock.
Admission admission(const Route& route, std::int64_t start_us, std::int64_t now_us,
                    std::size_t target);

bool verify(View original, View result);
using Journal = std::function<void(std::string_view)>;
nlohmann::json run(const Config& config, const std::array<std::string, 2>& executables,
                   const Journal& journal = {}, const volatile std::sig_atomic_t* cancel = nullptr);
} // namespace orbit::native
