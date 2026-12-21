#include "orbit/cli.hpp"

#include <ostream>
#include <string_view>

namespace orbit::cli {

int run(std::span<const char* const> arguments, std::ostream& output, std::ostream& error) {
    constexpr std::string_view usage = "Usage: orbit --help | --version\n";
    if (arguments.size() != 1) {
        error << "orbit: expected exactly one option\n" << usage;
        return 2;
    }

    const std::string_view option{arguments.front()};
    if (option == "--help") {
        output << usage << "\n  --help       Show this help\n"
               << "  --version    Show the ORBIT version\n";
        return 0;
    }
    if (option == "--version") {
        output << "orbit " << ORBIT_VERSION << '\n';
        return 0;
    }

    error << "orbit: unknown option '" << option << "'\n" << usage;
    return 2;
}

} // namespace orbit::cli
