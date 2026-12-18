#include "internal.hpp"
#include <algorithm>
#include <cmath>
#include <array>
#include <cstring>

namespace rasto {
namespace {

// Interpolate premultiplied color so invisible RGB does not bleed into edges.
Image alpha_space(const Image &input, bool premultiply) {
    if (input.channels() != 4)
        return input;
    Image out(input.size(), input.channels());
    for (int y = 0; y < input.rows; ++y) {
        const auto *src = input.ptr(y);
        auto *dst = out.ptr(y);
        for (int x = 0; x < input.cols; ++x) {
            const int a = src[4 * x + 3];
            dst[4 * x + 3] = static_cast<uchar>(a);
            for (int c = 0; c < 3; ++c) {
                int value = src[4 * x + c];
                dst[4 * x + c] = detail::saturate(premultiply ? (value * a + 127) / 255
                                                              : (a ? (value * 255 + a / 2) / a : 0));
            }
        }
    }
    return out;
}

// A whole-number reduction is the average of disjoint source rectangles.
// Use wide sums for large rectangles without per-pixel coefficient storage.
Image reduce_integer(const Image &src, Size size) {
    const int nx = src.cols / size.width, ny = src.rows / size.height;
    const int channels = src.channels();
    const std::int64_t count = static_cast<std::int64_t>(nx) * ny;
    Image out(size, src.channels());
    for (int y = 0; y < out.rows; ++y) {
        auto *dest = out.ptr(y);
        for (int x = 0; x < out.cols; ++x) {
            std::array<std::int64_t, 4> sums{};
            for (int j = 0; j < ny; ++j) {
                const auto *row = src.ptr(y * ny + j) + x * nx * channels;
                for (int i = 0; i < nx; ++i)
                    for (int c = 0; c < channels; ++c)
                        sums[c] += row[i * channels + c];
            }
            for (int c = 0; c < channels; ++c)
                dest[x * channels + c] = count >= 4096 || (nx == 2 && ny == 2)
                                             ? (sums[c] + count / 2) / count
                                             : std::lrint(sums[c] * (1.f / count));
        }
    }
    return out;
}

// Accumulate each source row once with precomputed fractional pixel coverage.
struct Weight {
    int src, dst;
    float value;
};
std::vector<Weight> coverage(int from, int to) {
    std::vector<Weight> weights;
    const double scale = double(from) / to;
    for (int i = 0; i < to; ++i) {
        const double left = i * scale, right = (i + 1) * scale;
        for (int x = int(left); x < from && x < right; ++x) {
            double overlap = std::min(right, x + 1.0) - std::max(left, double(x));
            if (overlap > 1e-3)
                weights.push_back({x, i, float(overlap / scale)});
        }
    }
    return weights;
}
template <int N> Image area(const Image &src, Size size) {
    auto xs = coverage(src.cols, size.width);
    Image out(size, N);
    std::vector<float> row(size.width * N), sum(row.size());
    int y = 0, last = -1;
    for (auto v : coverage(src.rows, size.height)) {
        if (v.dst != y) {
            for (int i = 0; i < size.width * N; ++i)
                out.ptr(y)[i] = std::lrint(sum[i]);
            ++y;
            std::fill(sum.begin(), sum.end(), 0);
        }
        // A source row straddling a boundary contributes to both adjacent rows.
        if (v.src != last) {
            last = v.src;
            auto p = src.ptr(v.src);
            std::fill(row.begin(), row.end(), 0);
            for (auto u : xs)
                for (int c = 0; c < N; ++c)
                    row[u.dst * N + c] += p[u.src * N + c] * u.value;
        }
        for (int i = 0; i < size.width * N; ++i)
            sum[i] += v.value * row[i];
    }
    for (int i = 0; i < size.width * N; ++i)
        out.ptr(y)[i] = std::lrint(sum[i]);
    return out;
}
struct Linear {
    int a, b, w;
};
Linear linear(int i, int from, int to, bool horizontal) {
    float x = float((i + 0.5) * from / to - 0.5);
    int a = int(std::floor(x));
    int w = std::lrint((x - a) * 2048);
    if (horizontal && (a < 0 || a >= from - 1))
        w = 0;
    return {std::max(0, a), std::min(from - 1, a + 1), w};
}
template <int N> Image bilinear(const Image &src, Size size) {
    Image out(size, N);
    std::vector<Linear> xs;
    for (int x = 0; x < size.width; ++x)
        xs.push_back(linear(x, src.cols, size.width, true));
    for (int y = 0; y < size.height; ++y) {
        auto v = linear(y, src.rows, size.height, false);
        auto p = src.ptr(v.a), q = src.ptr(v.b);
        auto d = out.ptr(y);
        for (auto u : xs) {
            for (int c = 0; c < N; ++c) {
                // Eleven fractional bits per axis, with intermediate truncation.
                int a = (p[u.a * N + c] * (2048 - u.w) + p[u.b * N + c] * u.w) >> 4;
                int b = (q[u.a * N + c] * (2048 - u.w) + q[u.b * N + c] * u.w) >> 4;
                *d++ = (((a * (2048 - v.w)) >> 16) + ((b * v.w) >> 16) + 2) >> 2;
            }
        }
    }
    return out;
}
template <int N> Image permute(const Image &src, bool swap, bool flip_x, bool flip_y) {
    Image out(swap ? Size{src.rows, src.cols} : src.size(), N);
    // Tile transposes to keep the source and destination rows in cache.
    for (int top = 0; top < out.rows; top += 32)
        for (int left = 0; left < out.cols; left += 32)
            for (int y = top; y < std::min(top + 32, out.rows); ++y) {
                auto d = out.ptr(y) + left * N;
                int v = flip_y ? out.rows - 1 - y : y;
                for (int x = left; x < std::min(left + 32, out.cols); ++x, d += N) {
                    int u = flip_x ? out.cols - 1 - x : x;
                    std::memcpy(d, swap ? src.ptr(u) + v * N : src.ptr(v) + u * N, N);
                }
            }
    return out;
}
// Long strips have always used full-precision inverse coordinates.
Image rotate_wide(const Image &src, Size size, double a, double b, double tx, double ty) {
    const uchar border = src.channels() == 4 ? 0 : 255;
    const int channels = src.channels();
    Image out(size, src.channels());
    std::memset(out.data, border, out.stride * out.rows);
    for (int y = 0; y < size.height; ++y) {
        auto *dest = out.ptr(y);
        const double bx = b * y + tx, by = a * y + ty;
        for (int x = 0; x < size.width; ++x) {
            const double sx = a * x + bx, sy = -b * x + by;
            if (sx <= -1 || sy <= -1 || sx >= src.cols || sy >= src.rows)
                continue;
            const int x0 = static_cast<int>(std::floor(sx)), y0 = static_cast<int>(std::floor(sy));
            const double dx = sx - x0, dy = sy - y0;
            std::array<double, 4> sum{};
            for (int j = 0; j < 2; ++j) {
                const int py = y0 + j;
                const auto *row = py >= 0 && py < src.rows ? src.ptr(py) : nullptr;
                for (int i = 0; i < 2; ++i) {
                    const int px = x0 + i;
                    const double weight = (j ? dy : 1 - dy) * (i ? dx : 1 - dx);
                    for (int c = 0; c < channels; ++c)
                        sum[c] +=
                            weight * (row && px >= 0 && px < src.cols ? row[px * channels + c] : border);
                }
            }
            for (int c = 0; c < channels; ++c)
                dest[x * channels + c] = std::lrint(sum[c]);
        }
    }
    return out;
}
template <int N> Image affine(const Image &src, Size size, double a, double b) {
    const double cx = (size.width - 1) * 0.5, cy = (size.height - 1) * 0.5;
    const double tx = (src.cols - 1) * 0.5 - a * cx - b * cy, ty = (src.rows - 1) * 0.5 + b * cx - a * cy;
    if (std::max({src.rows, src.cols, size.width, size.height}) >= std::numeric_limits<short>::max())
        return rotate_wide(src, size, a, b, tx, ty);
    Image out(size, N);
    const int border = N == 4 ? 0 : 255;
    // Inverse mapping, rounded to 1/32 pixel after adding 10-bit offsets.
    std::vector<int> dx(size.width), dy(size.width);
    for (int x = 0; x < size.width; ++x) {
        dx[x] = std::lrint(a * x * 1024);
        dy[x] = std::lrint(-b * x * 1024);
    }
    for (int y = 0; y < size.height; ++y) {
        auto d = out.ptr(y);
        int bx = std::lrint((b * y + tx) * 1024) + 16, by = std::lrint((a * y + ty) * 1024) + 16;
        for (int x = 0; x < size.width; ++x, d += N) {
            int u = (bx + dx[x]) >> 5, v = (by + dy[x]) >> 5;
            int i = u >> 5, j = v >> 5, fx = u & 31, fy = v & 31;
            if (unsigned(i) < unsigned(src.cols - 1) && unsigned(j) < unsigned(src.rows - 1)) {
                auto p = src.ptr(j) + i * N, q = p + src.stride;
                for (int c = 0; c < N; ++c)
                    d[c] = ((p[c] * (32 - fx) + p[c + N] * fx) * (32 - fy) +
                            (q[c] * (32 - fx) + q[c + N] * fx) * fy + 512) >>
                           10;
            } else if (i < -1 || j < -1 || i >= src.cols || j >= src.rows) {
                std::memset(d, border, N);
            } else {
                for (int c = 0; c < N; ++c) {
                    auto pixel = [&](int xx, int yy) {
                        return unsigned(xx) < unsigned(src.cols) && unsigned(yy) < unsigned(src.rows)
                                   ? int(src.ptr(yy)[xx * N + c])
                                   : border;
                    };
                    d[c] = ((pixel(i, j) * (32 - fx) + pixel(i + 1, j) * fx) * (32 - fy) +
                            (pixel(i, j + 1) * (32 - fx) + pixel(i + 1, j + 1) * fx) * fy + 512) >>
                           10;
                }
            }
        }
    }
    return out;
}
template <class F> Image dispatch(const Image &src, F fn) {
    if (src.channels() == 1)
        return fn(std::integral_constant<int, 1>{});
    if (src.channels() == 3)
        return fn(std::integral_constant<int, 3>{});
    return fn(std::integral_constant<int, 4>{});
}
} // namespace

Image flatten(const Image &image, Bgr background) {
    detail::check(image);
    if (image.channels() != 4)
        return image;
    Image out(image.size(), 3);
    for (int y = 0; y < image.rows; ++y) {
        const auto *src = image.ptr(y);
        auto *dst = out.ptr(y);
        for (int x = 0; x < image.cols; ++x) {
            const int a = src[4 * x + 3];
            for (int c = 0; c < 3; ++c) {
                dst[3 * x + c] =
                    static_cast<uchar>((a * src[4 * x + c] + (255 - a) * background[c] + 127) / 255);
            }
        }
    }
    return out;
}
Image orient(const Image &image, Orientation orientation) {
    detail::check(image);
    const int index = static_cast<int>(orientation);
    if (index < 1 || index > 8)
        throw std::invalid_argument("unknown EXIF orientation");
    if (index == 1)
        return image;
    return dispatch(image, [&](auto n) {
        return permute<n>(image, index >= 5, index == 2 || index == 3 || index == 6 || index == 7,
                          index == 3 || index == 4 || index == 7 || index == 8);
    });
}
Image mirror(const Image &image, Axis axis) {
    if (axis != Axis::horizontal && axis != Axis::vertical)
        throw std::invalid_argument("unknown mirror axis");
    return orient(image, axis == Axis::horizontal ? Orientation::mirror_x : Orientation::mirror_y);
}
Image turn(const Image &image, int quarters) {
    constexpr Orientation directions[] = {Orientation::upright, Orientation::clockwise,
                                          Orientation::half_turn, Orientation::counterclockwise};
    return orient(image, directions[(quarters % 4 + 4) % 4]);
}
Image rotate(const Image &image, double degrees) {
    detail::check(image);
    if (!std::isfinite(degrees))
        throw std::invalid_argument("angle must be finite");
    degrees = std::remainder(degrees, 360.0);
    if (std::fmod(degrees, 90.0) == 0)
        return turn(image, static_cast<int>(degrees / 90));
    const double radians = degrees * (std::acos(-1.0) / 180);
    const double a = std::cos(radians), b = std::sin(radians);
    Size size{int(std::ceil(image.cols * std::abs(a) + image.rows * std::abs(b))),
              int(std::ceil(image.cols * std::abs(b) + image.rows * std::abs(a)))};
    detail::check_size(size.width, size.height);
    auto src = alpha_space(image, true);
    auto out = dispatch(src, [&](auto n) { return affine<n>(src, size, a, b); });
    return alpha_space(out, false);
}
Image crop(const Image &image, Rect region) {
    detail::check(image);
    if (region.width <= 0 || region.height <= 0 || region.x < 0 || region.y < 0 ||
        region.x > image.cols - region.width || region.y > image.rows - region.height)
        throw std::invalid_argument("crop must lie inside image");
    Image view = image;
    view.data += region.y * image.stride + region.x * image.channels();
    view.cols = region.width;
    view.rows = region.height;
    return view;
}
Image resize(const Image &image, Size target) {
    detail::check(image);
    if (target.width < 0 || target.height < 0)
        throw std::invalid_argument("negative target size");
    if (!target.width && !target.height)
        return image;
    std::int64_t w = target.width, h = target.height;
    if (!w)
        w = std::max<std::int64_t>(1, (h * image.cols + image.rows / 2) / image.rows);
    if (!h)
        h = std::max<std::int64_t>(1, (w * image.rows + image.cols / 2) / image.cols);
    detail::check_size(w, h);
    target = Size{static_cast<int>(w), static_cast<int>(h)};
    if (target == image.size())
        return image;
    Image out;
    auto src = detail::resampling_input(alpha_space(image, true));
    const bool exact = src.cols % w == 0 && src.rows % h == 0;
    if (exact)
        out = reduce_integer(src, target);
    else
        out = dispatch(src, [&](auto n) {
            return w <= src.cols && h <= src.rows ? area<n>(src, target) : bilinear<n>(src, target);
        });
    return alpha_space(out, false);
}
Image transform(const Image &image, const Transform &op) {
    auto out = turn(resize(image, op.size), op.clockwise_quarters);
    if (op.mirror_horizontal && op.mirror_vertical)
        return turn(out, 2);
    if (op.mirror_horizontal)
        return mirror(out, Axis::horizontal);
    if (op.mirror_vertical)
        return mirror(out, Axis::vertical);
    return out;
}
} // namespace rasto
