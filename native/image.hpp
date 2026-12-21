#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace orbit::native {
using Bytes = std::vector<std::uint8_t>;
using View = std::span<const std::uint8_t>;
inline constexpr std::size_t side = 1024;
inline constexpr std::size_t input_size = side * side;
inline constexpr std::size_t output_size = input_size / 16;

Bytes tile();
Bytes downsample(View image, std::size_t width, std::size_t height);
std::uint32_t checksum(View bytes);
} // namespace orbit::native
