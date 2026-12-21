#include "orbit/cli.hpp"

#include <cstddef>
#include <iostream>
#include <span>

int main(int argc, char** argv) {
    const std::span arguments{argv, static_cast<std::size_t>(argc)};
    return orbit::cli::run(arguments.empty() ? arguments : arguments.subspan(1), std::cout,
                           std::cerr);
}
