#pragma once
#include <rasto/rasto.hpp>
#include <stdexcept>
#include <limits>
#include <algorithm>
#include <cmath>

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
    if (!image.data || image.stride < static_cast<std::size_t>(image.cols) * image.channels())
        throw std::invalid_argument("invalid image storage");
}
inline uchar saturate(int n) { return static_cast<uchar>(std::clamp(n, 0, 255)); }
Image erode(const Image &gray);
inline bool needs_compact_rows(std::size_t step, std::size_t row_bytes, int rows) {
    constexpr auto limit = static_cast<std::size_t>(std::numeric_limits<int>::max());
    return step > limit || (rows > 1 && step > (limit - row_bytes) / static_cast<std::size_t>(rows - 1));
}
inline Image resampling_input(const Image &src) {
    const auto bytes = static_cast<std::size_t>(src.cols) * src.channels();
    return needs_compact_rows(src.stride, bytes, src.rows) ? src.clone() : src;
}
} // namespace rasto::detail
