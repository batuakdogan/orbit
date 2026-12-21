#pragma once

#include <iosfwd>
#include <span>

namespace orbit::cli {

int run(std::span<const char* const> arguments, std::ostream& output, std::ostream& error);

} // namespace orbit::cli
