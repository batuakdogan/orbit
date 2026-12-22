#pragma once

#include "orbit/orbital.hpp"

#include <functional>
#include <optional>
#include <streambuf>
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
    std::string_view faults{};
};

// The parity check opts into exact journal comparison. Ordinary runs have no sink.
class Journal final : public std::streambuf {
  public:
    std::string bytes;

  private:
    std::streamsize xsputn(const char* source, std::streamsize count) override {
        const auto n = static_cast<std::size_t>(count);
        if (n > std::size_t{4} * 1024 * 1024 - bytes.size())
            return 0;
        bytes.append(source, n);
        return count;
    }
};

using Open = std::function<std::string(experiment::Scenario, experiment::Policy)>;
std::string run(const Request& request, const Open& open = {});
nlohmann::json report(const experiment::Session& session);
std::string error(std::string_view category, std::string_view where, std::string_view message);

} // namespace orbit::adapter
