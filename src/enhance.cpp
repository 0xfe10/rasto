#include "internal.hpp"

namespace rasto {
Image grayscale(const Image &image) {
    detail::check(image);
    if (image.channels() == 1)
        return image;
    auto src = flatten(image);
    Image out(src.size(), 1);
    for (int y = 0; y < src.rows; ++y) {
        auto p = src.ptr(y);
        for (int x = 0; x < src.cols; ++x, p += 3)
            out.ptr(y)[x] = (3735 * p[0] + 19235 * p[1] + 9798 * p[2] + 16384) >> 15;
    }
    return out;
}

Image sharpen(const Image &image, Sharpen strength) {
    if (strength != Sharpen::light && strength != Sharpen::strong)
        throw std::invalid_argument("unknown sharpening strength");
    auto src = flatten(image);
    Image out(src.size(), src.channels());
    int n = src.channels(), width = n * src.cols;
    for (int y = 0; y < src.rows; ++y) {
        auto a = src.ptr(std::max(0, y - 1)), b = src.ptr(y), c = src.ptr(std::min(y + 1, src.rows - 1));
        auto d = out.ptr(y);
        for (int x = 0; x < width; ++x) {
            int l = x < n ? x : x - n, r = x + n >= width ? x : x + n;
            int value = 5 * b[x] - b[l] - b[r] - a[x] - c[x];
            if (strength == Sharpen::strong)
                value += 4 * b[x] - a[l] - a[r] - c[l] - c[r];
            d[x] = detail::saturate(value);
        }
    }
    return out;
}

Image detail::erode(const Image &src) {
    Image out(src.size(), 1);
    for (int y = 0; y < src.rows; ++y) {
        auto a = src.ptr(std::max(0, y - 1)), b = src.ptr(y), c = src.ptr(std::min(y + 1, src.rows - 1));
        auto min_column = [&](int x) { return std::min({a[x], b[x], c[x]}); };
        uchar left = min_column(0), center = left;
        for (int x = 0; x < src.cols; ++x) {
            uchar right = min_column(std::min(x + 1, src.cols - 1));
            out.ptr(y)[x] = std::min({left, center, right});
            left = center;
            center = right;
        }
    }
    return out;
}

namespace {
// CLAHE extends partial tiles by reflecting without repeating the edge pixel.
int reflect(int i, int length) {
    if (length == 1)
        return 0;
    return i < length ? i : 2 * length - 2 - i;
}
using Lut = std::array<uchar, 256>;
Lut histogram(const Image &gray, int left, int top, int width, int height, int clip) {
    std::array<int, 256> bins{};
    for (int y = top; y < top + height; ++y) {
        auto row = gray.ptr(reflect(y, gray.rows));
        for (int x = left; x < left + width; ++x)
            ++bins[row[reflect(x, gray.cols)]];
    }
    const int limit = std::max(1, int(double(clip) * width * height / 256));
    int excess = 0;
    for (auto &bin : bins) {
        excess += std::max(0, bin - limit);
        bin = std::min(bin, limit);
    }
    int residual = excess % 256;
    if (residual)
        for (int i = 0, step = 256 / residual; residual > 0; i += step, --residual)
            ++bins[i];
    Lut lut;
    int total = 0;
    float scale = 255.f / (width * height);
    for (int i = 0; i < 256; ++i) {
        total += bins[i] + excess / 256;
        lut[i] = std::lrint(total * scale);
    }
    return lut;
}
struct Tile {
    int lo, hi;
    float w;
};
Tile tile(int x, int width, int count) {
    float pos = x * (1.f / width) - 0.5f;
    int lo = int(std::floor(pos));
    return {std::max(0, lo), std::min(count - 1, lo + 1), pos - lo};
}

// Separable Gaussian with replicated borders. The illumination estimate uses
// 8-bit fixed-point coefficients with rounding error carried toward the center.
Image blur(const Image &src, int radius, double sigma, bool fixed) {
    std::vector<float> weights(2 * radius + 1);
    double sum = 0;
    for (int i = -radius; i <= radius; ++i)
        sum += std::exp(-0.5 * i * i / (sigma * sigma));
    double error = 0;
    int used = 0;
    for (int i = 0; i <= radius; ++i) {
        double w = std::exp(-0.5 * (radius - i) * (radius - i) / (sigma * sigma)) / sum;
        if (fixed) {
            double scaled = w * 256 + error;
            int q = i == radius ? 256 - 2 * used : int(std::lrint(scaled));
            error = scaled - q;
            used += q;
            w = q / 256.;
        }
        weights[i] = weights[2 * radius - i] = float(w);
    }
    Image out(src.size(), 1);
    int rows = std::min(src.rows, 2 * radius + 1);
    std::vector<float> ring(rows * src.cols), acc(src.cols);
    int next = 0;
    for (int y = 0; y < src.rows; ++y) {
        for (; next <= std::min(src.rows - 1, y + radius); ++next) {
            auto line = ring.data() + (next % rows) * src.cols;
            auto p = src.ptr(next);
            for (int x = 0; x < src.cols; ++x) {
                float v = 0;
                for (int i = -radius; i <= radius; ++i)
                    v += weights[i + radius] * p[std::clamp(x + i, 0, src.cols - 1)];
                line[x] = v;
            }
        }
        std::fill(acc.begin(), acc.end(), 0);
        for (int i = -radius; i <= radius; ++i) {
            auto line = ring.data() + (std::clamp(y + i, 0, src.rows - 1) % rows) * src.cols;
            for (int x = 0; x < src.cols; ++x)
                acc[x] += weights[i + radius] * line[x];
        }
        for (int x = 0; x < src.cols; ++x)
            out.ptr(y)[x] = fixed ? int(acc[x] + 0.5f) : std::lrint(acc[x]);
    }
    return out;
}
} // namespace

Image local_contrast(const Image &image, Contrast contrast) {
    auto gray = grayscale(image);
    if (contrast != Contrast::normal && contrast != Contrast::ink)
        throw std::invalid_argument("unknown contrast mode");
    bool solid = true;
    for (int y = 0; y < gray.rows && solid; ++y)
        solid = std::all_of(gray.ptr(y), gray.ptr(y) + gray.cols, [&](uchar p) { return p == gray.data[0]; });
    if (solid)
        return gray;
    bool ink = contrast == Contrast::ink;
    int tiles = ink ? 10 : 8;
    int nx = std::clamp(gray.cols / 16, 1, tiles), ny = std::clamp(gray.rows / 16, 1, tiles);
    bool pad = gray.cols % nx || gray.rows % ny;
    int w = gray.cols / nx + pad, h = gray.rows / ny + pad;
    std::vector<Lut> tables;
    for (int y = 0; y < ny; ++y)
        for (int x = 0; x < nx; ++x)
            tables.push_back(histogram(gray, x * w, y * h, w, h, ink ? 4 : 2));
    Image out(gray.size(), 1);
    for (int y = 0; y < gray.rows; ++y) {
        auto v = tile(y, h, ny);
        for (int x = 0; x < gray.cols; ++x) {
            auto u = tile(x, w, nx);
            auto p = gray.ptr(y)[x];
            auto blend = [&](int j) {
                return tables[j * nx + u.lo][p] * (1 - u.w) + tables[j * nx + u.hi][p] * u.w;
            };
            out.ptr(y)[x] = std::lrint(blend(v.lo) * (1 - v.w) + blend(v.hi) * v.w);
        }
    }
    return ink ? detail::erode(out) : out;
}
Image scan_binary(const Image &image) {
    auto gray = grayscale(image);
    auto out = blur(gray, 27, 8.6, false);
    for (int y = 0; y < gray.rows; ++y)
        for (int x = 0; x < gray.cols; ++x)
            out.ptr(y)[x] = gray.ptr(y)[x] > out.ptr(y)[x] - 10 ? 255 : 0;
    return out;
}
Image enhance_gray(const Image &image) { return sharpen(local_contrast(image), Sharpen::light); }
Image scan_enhance(const Image &image) {
    auto gray = grayscale(image);
    auto small = resize(gray, {std::max(1, gray.cols / 8), std::max(1, gray.rows / 8)});
    auto background = resize(blur(small, 12, 4, true), gray.size());
    Image normalized(gray.size(), 1);
    for (int y = 0; y < gray.rows; ++y)
        for (int x = 0; x < gray.cols; ++x)
            normalized.ptr(y)[x] =
                detail::saturate(gray.ptr(y)[x] * 235 / std::max<int>(16, background.ptr(y)[x]));
    return enhance_gray(normalized);
}
} // namespace rasto
