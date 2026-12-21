#pragma once

#include <iosfwd>
#include <span>
#include <stdexcept>

namespace orbit::cli {

struct UsageError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

void orbital_command(std::span<const char* const> args, std::ostream& output);
int run(std::span<const char* const> arguments, std::ostream& output, std::ostream& error);

} // namespace orbit::cli
