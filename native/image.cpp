#include "image.hpp"

#include <stdexcept>

namespace orbit::native {
Bytes tile() {
    Bytes pixels(input_size);
    for (std::size_t y = 0; y < side; ++y) {
        for (std::size_t x = 0; x < side; ++x) {
            pixels[y * side + x] = static_cast<std::uint8_t>((3 * x + 7 * y + (x * y) / 257) % 256);
        }
    }
    return pixels;
}

Bytes downsample(View image, std::size_t width, std::size_t height) {
    if (!width || !height || width % 4 || height % 4 || width > input_size / height ||
        width * height != image.size()) {
        throw std::invalid_argument("expected a complete grayscale tile with 4x4 blocks");
    }
    Bytes result(image.size() / 16);
    for (std::size_t row = 0; row < height; row += 4) {
        for (std::size_t col = 0; col < width; col += 4) {
            unsigned sum = 0;
            for (std::size_t dy = 0; dy < 4; ++dy)
                for (std::size_t dx = 0; dx < 4; ++dx)
                    sum += image[(row + dy) * width + col + dx];
            result[row / 4 * (width / 4) + col / 4] = static_cast<std::uint8_t>(sum / 16);
        }
    }
    return result;
}

// FNV-1a detects accidental input corruption. Acceptance compares all output bytes.
std::uint32_t checksum(View bytes) {
    std::uint32_t hash = 2166136261U;
    for (auto byte : bytes)
        hash = (hash ^ byte) * 16777619U;
    return hash;
}
} // namespace orbit::native
