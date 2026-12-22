#include "run.hpp"

#include <cstdlib>
#include <cstring>
#include <malloc.h>

extern "C" {
const char* orbit_info() noexcept {
    return R"({"version":")" ORBIT_VERSION R"(","scenario":1,"trace":"orbit.contacts.v1",)"
           R"("configuration":"orbit.experiment.v1","workload":"orbit.workload.v1"})";
}

std::size_t orbit_live_bytes() noexcept {
    return mallinfo().uordblks;
}

// The adapter owns all input buffers until return and frees each result after copying.
char* orbit_run(const char* input, const char* config, const char* workload, const char* policy,
                bool audit, bool generate_only) noexcept {
    if (!input)
        return nullptr;
    try {
        const auto optional = [](const char* value) -> std::optional<std::string_view> {
            if (value)
                return value;
            return std::nullopt;
        };
        const auto output = orbit::adapter::run({input, optional(config), optional(workload),
                                                 policy ? policy : "", audit, generate_only});
        auto* copy = static_cast<char*>(std::malloc(output.size() + 1));
        if (copy)
            std::memcpy(copy, output.c_str(), output.size() + 1);
        return copy;
    } catch (...) {
        // No C++ exception may escape the ABI, even while constructing an error.
        return nullptr;
    }
}
}
