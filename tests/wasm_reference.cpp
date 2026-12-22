#include "wasm/run.hpp"

#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
std::string read(const char* path) {
    std::ifstream input(path, std::ios::binary);
    if (!input)
        throw std::runtime_error("cannot read reference input");
    return {std::istreambuf_iterator<char>(input), {}};
}
} // namespace

int main(int argc, char** argv) try {
    if (argc != 4 && argc != 6 && argc != 7)
        return 2;
    const auto input = read(argv[3]);
    const auto config = argc >= 6 ? read(argv[4]) : std::string{};
    const auto workload = argc >= 6 ? read(argv[5]) : std::string{};
    orbit::adapter::Request request{input, {}, {}, argv[1], std::string_view{argv[2]} == "audit"};
    if (argc >= 6) {
        request.configuration = config;
        request.workload = workload;
    }
    const auto faults = argc == 7 ? read(argv[6]) : std::string{};
    request.faults = faults;
    const int runs = std::string_view{argv[2]} == "measure" ? 7 : 1;
    for (int i = 0; i < runs; ++i)
        std::cout << orbit::adapter::run(request) << '\n';
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
