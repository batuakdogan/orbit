#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace orbit::adapter {

struct Request {
    std::string_view input;
    std::optional<std::string_view> configuration;
    std::optional<std::string_view> workload;
    std::string_view policy;
    bool audit{};
    bool generate_only{};
};

std::string run(const Request& request);

} // namespace orbit::adapter
