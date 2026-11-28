#include "internal.hpp"
#include <opencv2/imgproc.hpp>
#include <algorithm>
#include <array>
#include <cmath>

namespace rasto {
namespace {
struct Tap {
    int dx, dy, weight;
};
struct Kernel {
    const Tap *taps;
    int count, divisor, rows;
};
template <std::size_t N> constexpr Kernel kernel(const Tap (&taps)[N], int divisor, int rows) {
    return {taps, static_cast<int>(N), divisor, rows};
}
Kernel diffusion_kernel(Diffusion method) {
    static constexpr Tap floyd[] = {{1, 0, 7}, {-1, 1, 3}, {0, 1, 5}, {1, 1, 1}};
    static constexpr Tap jjn[] = {{1, 0, 7}, {2, 0, 5},  {-2, 1, 3}, {-1, 1, 5}, {0, 1, 7}, {1, 1, 5},
                                  {2, 1, 3}, {-2, 2, 1}, {-1, 2, 3}, {0, 2, 5},  {1, 2, 3}, {2, 2, 1}};
    static constexpr Tap sierra[] = {{1, 0, 5}, {2, 0, 3}, {-2, 1, 2}, {-1, 1, 4}, {0, 1, 5},
                                     {1, 1, 4}, {2, 1, 2}, {-1, 2, 2}, {0, 2, 3},  {1, 2, 2}};
    static constexpr Tap stevenson[] = {{2, 0, 32}, {-3, 1, 12}, {-1, 1, 26}, {1, 1, 30},
                                        {3, 1, 16}, {-2, 2, 12}, {0, 2, 26},  {2, 2, 12},
                                        {-3, 3, 5}, {-1, 3, 12}, {1, 3, 12},  {3, 3, 5}};
    switch (method) {
    case Diffusion::floyd_steinberg:
        return kernel(floyd, 16, 2);
    case Diffusion::jarvis_judice_ninke:
        return kernel(jjn, 48, 3);
    case Diffusion::sierra:
        return kernel(sierra, 32, 3);
    case Diffusion::stevenson_arce:
        return kernel(stevenson, 200, 4);
    }
    throw std::invalid_argument("unknown diffusion mode");
}

Image tone(const Image &gray, double gamma, double contrast) {
    cv::Mat table(1, 256, CV_8U);
    for (int i = 0; i < 256; ++i) {
        const auto v = std::clamp((i / 255.0 - 0.5) * contrast + 0.5, 0.0, 1.0);
        table.at<uchar>(0, i) = cv::saturate_cast<uchar>(255 * std::pow(v, gamma));
    }
    Image out;
    cv::LUT(gray, table, out);
    return out;
}
} // namespace

Image dither(const Image &image, Diffusion method) {
    auto gray = grayscale(image);
    auto k = diffusion_kernel(method);
    Image out(gray.size(), CV_8U);
    // Three guard columns on each side absorb weights falling off a row.
    // Only forward rows are retained. Error is accumulated in divisor units.
    const int stride = gray.cols + 6;
    std::vector<int> errors(static_cast<std::size_t>(stride) * k.rows);
    for (int y = 0; y < gray.rows; ++y) {
        std::array<int *, 4> rows{};
        for (int r = 0; r < k.rows; ++r)
            rows[r] = errors.data() + ((y + r) % k.rows) * stride + 3;
        auto *dst = out.ptr<uchar>(y);
        const auto *src = gray.ptr<uchar>(y);
        for (int x = 0; x < gray.cols; ++x) {
            const int value = std::clamp(src[x] + rows[0][x] / k.divisor, 0, 255);
            dst[x] = value >= 128 ? 255 : 0;
            const int error = value - dst[x];
            for (int i = 0; i < k.count; ++i) {
                const auto &tap = k.taps[i];
                rows[tap.dy][x + tap.dx] += error * tap.weight;
            }
        }
        std::fill_n(rows[0] - 3, stride, 0);
    }
    return out;
}

Image print(const Image &image, PrintStyle style) {
    auto gray = grayscale(image);
    switch (style) {
    case PrintStyle::enhanced_jjn:
        return dither(enhance_gray(gray), Diffusion::jarvis_judice_ninke);
    case PrintStyle::tattoo:
        return dither(sharpen(tone(gray, 0.9, 1.25), Sharpen::light), Diffusion::jarvis_judice_ninke);
    case PrintStyle::floyd_plus:
        return dither(sharpen(tone(gray, 1.15, 1.12), Sharpen::light), Diffusion::floyd_steinberg);
    case PrintStyle::sierra_gamma:
        return dither(tone(gray, cv::mean(gray)[0] > 160 ? 1.2 : 0.8, 1.0), Diffusion::sierra);
    case PrintStyle::copybook:
        return dither(tone(gray, 1.5, 1.0), Diffusion::floyd_steinberg);
    case PrintStyle::dark_text: {
        Image expanded;
        cv::erode(gray, expanded, cv::Mat(), {-1, -1}, 1, cv::BORDER_REPLICATE | cv::BORDER_ISOLATED);
        cv::addWeighted(gray, 0.6, expanded, 0.4, 0, expanded);
        return dither(sharpen(expanded, Sharpen::light), Diffusion::floyd_steinberg);
    }
    }
    throw std::invalid_argument("unknown print style");
}

Bytes pack_mono(const Image &binary) {
    detail::check(binary);
    if (binary.channels() != 1)
        throw std::invalid_argument("packing requires binary Gray8");
    const std::size_t stride = (binary.cols + 7) / 8;
    Bytes bytes(stride * binary.rows, 0);
    for (int y = 0; y < binary.rows; ++y) {
        auto *dst = bytes.data() + stride * y;
        const auto *src = binary.ptr<uchar>(y);
        for (int x = 0; x < binary.cols; ++x) {
            if (src[x] == 0)
                dst[x / 8] |= static_cast<uchar>(0x80 >> (x % 8));
            else if (src[x] != 255)
                throw std::invalid_argument("packing requires values 0 and 255");
        }
    }
    return bytes;
}
} // namespace rasto
