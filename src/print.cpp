#include "internal.hpp"
#include <algorithm>
#include <array>
#include <cmath>

namespace rasto {
namespace {
struct Tap {
    int dx, dy, weight;
};
static constexpr Tap sierra[] = {{-2, 1, 2}, {-1, 1, 4}, {0, 1, 5}, {1, 1, 4},
                                 {2, 1, 2},  {-1, 2, 2}, {0, 2, 3}, {1, 2, 2}};
using Curve = std::array<uchar, 256>;
template <int Divisor, int Rows, int Right, int Right2, std::size_t N>
Image diffuse(const Image &gray, const Tap (&taps)[N], const Curve *curve = nullptr) {
    Image out(gray.size(), 1);
    // Three guard columns on each side absorb weights falling off a row.
    // Only forward rows are retained. Error is accumulated in divisor units.
    const int stride = gray.cols + 6;
    std::vector<int> errors(static_cast<std::size_t>(stride) * Rows);
    for (int y = 0; y < gray.rows; ++y) {
        std::array<int *, 4> rows{};
        for (int r = 0; r < Rows; ++r)
            rows[r] = errors.data() + ((y + r) % Rows) * stride + 3;
        auto *dst = out.ptr(y);
        const auto *src = gray.ptr(y);
        // Same-row taps only reach the next two pixels.
        int next = 0, pending = 0;
        for (int x = 0; x < gray.cols; ++x) {
            const int pixel = curve ? (*curve)[src[x]] : src[x];
            const int value = std::clamp(pixel + (rows[0][x] + next) / Divisor, 0, 255);
            dst[x] = value >= 128 ? 255 : 0;
            const int error = value - dst[x];
            next = pending + Right * error;
            pending = Right2 * error;
            for (const auto &tap : taps) {
                rows[tap.dy][x + tap.dx] += error * tap.weight;
            }
        }
        std::fill_n(rows[0] - 3, stride, 0);
    }
    return out;
}

Curve tone_curve(double gamma, double contrast) {
    Curve table;
    for (int i = 0; i < 256; ++i) {
        const auto v = std::clamp((i / 255.0 - 0.5) * contrast + 0.5, 0.0, 1.0);
        table[i] = std::lrint(255 * std::pow(v, gamma));
    }
    return table;
}
Image tone(const Image &gray, double gamma, double contrast) {
    auto table = tone_curve(gamma, contrast);
    Image out(gray.size(), 1);
    for (int y = 0; y < gray.rows; ++y)
        for (int x = 0; x < gray.cols; ++x)
            out.ptr(y)[x] = table[gray.ptr(y)[x]];
    return out;
}
} // namespace

Image dither(const Image &image, Diffusion method) {
    auto gray = grayscale(image);
    static constexpr Tap floyd[] = {{-1, 1, 3}, {0, 1, 5}, {1, 1, 1}};
    static constexpr Tap jjn[] = {{-2, 1, 3}, {-1, 1, 5}, {0, 1, 7}, {1, 1, 5}, {2, 1, 3},
                                  {-2, 2, 1}, {-1, 2, 3}, {0, 2, 5}, {1, 2, 3}, {2, 2, 1}};
    static constexpr Tap stevenson[] = {{-3, 1, 12}, {-1, 1, 26}, {1, 1, 30}, {3, 1, 16},
                                        {-2, 2, 12}, {0, 2, 26},  {2, 2, 12}, {-3, 3, 5},
                                        {-1, 3, 12}, {1, 3, 12},  {3, 3, 5}};
    switch (method) {
    case Diffusion::floyd_steinberg:
        return diffuse<16, 2, 7, 0>(gray, floyd);
    case Diffusion::jarvis_judice_ninke:
        return diffuse<48, 3, 7, 5>(gray, jjn);
    case Diffusion::sierra:
        return diffuse<32, 3, 5, 3>(gray, sierra);
    case Diffusion::stevenson_arce:
        return diffuse<200, 4, 0, 32>(gray, stevenson);
    }
    throw std::invalid_argument("unknown diffusion mode");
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
    case PrintStyle::sierra_gamma: {
        std::int64_t sum = 0;
        for (int y = 0; y < gray.rows; ++y)
            for (int x = 0; x < gray.cols; ++x)
                sum += gray.ptr(y)[x];
        auto curve = tone_curve(sum > 160LL * gray.rows * gray.cols ? 1.2 : 0.8, 1.0);
        return diffuse<32, 3, 5, 3>(gray, sierra, &curve);
    }
    case PrintStyle::copybook:
        return dither(tone(gray, 1.5, 1.0), Diffusion::floyd_steinberg);
    case PrintStyle::dark_text: {
        Image expanded = detail::erode(gray);
        for (int y = 0; y < gray.rows; ++y)
            for (int x = 0; x < gray.cols; ++x)
                expanded.ptr(y)[x] = (3 * gray.ptr(y)[x] + 2 * expanded.ptr(y)[x] + 2) / 5;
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
        const auto *src = binary.ptr(y);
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
