#pragma once
#include <rasto/rasto.hpp>
#include <stdexcept>

namespace rasto::detail {

// Bounds all public image sizes, including expanded rotation targets.
inline void check_size(std::int64_t width, std::int64_t height) {
    constexpr std::int64_t max_pixels = 64 * 1024 * 1024;
    constexpr std::int64_t max_edge = 65535;
    if (width <= 0 || height <= 0 || width > max_edge || height > max_edge ||
        width * height > max_pixels) {
        throw std::invalid_argument("image dimensions outside supported range");
    }
}
inline void check(const Image &image) {
    check_size(image.cols, image.rows);
    if (image.dims != 2 || image.empty() ||
        (image.type() != CV_8UC1 && image.type() != CV_8UC3 && image.type() != CV_8UC4)) {
        throw std::invalid_argument("expected an 8-bit gray, BGR or BGRA image");
    }
}
} // namespace rasto::detail
