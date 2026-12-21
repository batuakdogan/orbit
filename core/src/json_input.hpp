#pragma once
#include <nlohmann/json.hpp>

#include <cstdint>
#include <initializer_list>
#include <istream>
#include <limits>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace orbit::experiment::input {
using Json = nlohmann::json;
inline void require(bool condition, const std::string& message) {
    if (!condition) {
        throw std::invalid_argument(message);
    }
}

inline void fields(const Json& object, std::initializer_list<const char*> keys) {
    require(object.is_object(), "expected JSON object");
    for (const auto* key : keys) {
        require(object.contains(key), std::string{"missing field: "} + key);
    }
    require(object.size() == keys.size(), "unexpected JSON field");
}

inline std::int64_t integer(const Json& object, const char* key) {
    const auto& value = object.at(key);
    require(value.is_number_unsigned() &&
                value.get<std::uint64_t>() <= std::numeric_limits<std::int64_t>::max(),
            std::string{key} + " must be a nonnegative signed 64-bit integer");
    return value.get<std::int64_t>();
}

inline bool identifier(std::string_view value) {
    constexpr std::string_view allowed =
        "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-";
    return !value.empty() && value.find_first_not_of(allowed) == std::string_view::npos;
}

inline Json parse(std::istream& source) {
    // The default DOM parser would silently overwrite earlier values for a repeated key.
    std::vector<std::set<std::string>> keys;
    return Json::parse(source, [&](int depth, Json::parse_event_t event, const Json& value) {
        require(depth <= 8, "JSON nesting too deep");
        if (event == Json::parse_event_t::object_start) {
            keys.emplace_back();
        } else if (event == Json::parse_event_t::key) {
            const auto& key = value.get_ref<const std::string&>();
            require(keys.back().insert(key).second, "duplicate JSON field: " + key);
        } else if (event == Json::parse_event_t::object_end) {
            keys.pop_back();
        }
        return true;
    });
}
} // namespace orbit::experiment::input
