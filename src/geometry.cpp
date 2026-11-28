#include "internal.hpp"
#include <opencv2/imgproc.hpp>
#include <algorithm>
#include <cmath>
#include <array>

namespace rasto {
namespace {

// Interpolate premultiplied color so invisible RGB does not bleed into edges.
Image alpha_space(const Image &input, bool premultiply) {
    if (input.channels() != 4)
        return input;
    Image out(input.size(), input.type());
    for (int y = 0; y < input.rows; ++y) {
        const auto *src = input.ptr<cv::Vec4b>(y);
        auto *dst = out.ptr<cv::Vec4b>(y);
        for (int x = 0; x < input.cols; ++x) {
            const int a = src[x][3];
            dst[x][3] = static_cast<uchar>(a);
            for (int c = 0; c < 3; ++c) {
                int value = src[x][c];
                dst[x][c] = cv::saturate_cast<uchar>(premultiply ? (value * a + 127) / 255
                                                                 : (a ? (value * 255 + a / 2) / a : 0));
            }
        }
    }
    return out;
}

// A whole-number reduction is the average of disjoint source rectangles.
// The general OpenCV byte path accumulates in int. Accumulate wide for large
// rectangles without allocating one coefficient/offset entry per source pixel.
Image reduce_integer(const Image &src, cv::Size size) {
    const int nx = src.cols / size.width, ny = src.rows / size.height;
    const int channels = src.channels();
    const std::int64_t count = static_cast<std::int64_t>(nx) * ny;
    Image out(size, src.type());
    for (int y = 0; y < out.rows; ++y) {
        auto *dest = out.ptr<uchar>(y);
        for (int x = 0; x < out.cols; ++x) {
            std::array<std::int64_t, 4> sums{};
            for (int j = 0; j < ny; ++j) {
                const auto *row = src.ptr<uchar>(y * ny + j) + x * nx * channels;
                for (int i = 0; i < nx; ++i)
                    for (int c = 0; c < channels; ++c)
                        sums[c] += row[i * channels + c];
            }
            for (int c = 0; c < channels; ++c)
                dest[x * channels + c] = static_cast<uchar>((sums[c] + count / 2) / count);
        }
    }
    return out;
}

// OpenCV's CPU affine sampler stores coordinates in signed shorts. For long
// strips use inverse coordinates directly, with the same constant border.
Image rotate_wide(const Image &src, const cv::Mat &matrix, cv::Size size, uchar border) {
    cv::Matx23d inv;
    cv::invertAffineTransform(matrix, inv);
    const int channels = src.channels();
    Image out(size, src.type(), cv::Scalar::all(border));
    for (int y = 0; y < size.height; ++y) {
        auto *dest = out.ptr<uchar>(y);
        const double bx = inv(0, 1) * y + inv(0, 2), by = inv(1, 1) * y + inv(1, 2);
        for (int x = 0; x < size.width; ++x) {
            const double sx = inv(0, 0) * x + bx, sy = inv(1, 0) * x + by;
            if (sx <= -1 || sy <= -1 || sx >= src.cols || sy >= src.rows)
                continue;
            const int x0 = static_cast<int>(std::floor(sx)), y0 = static_cast<int>(std::floor(sy));
            const double dx = sx - x0, dy = sy - y0;
            std::array<double, 4> sum{};
            for (int j = 0; j < 2; ++j) {
                const int py = y0 + j;
                const auto *row = py >= 0 && py < src.rows ? src.ptr<uchar>(py) : nullptr;
                for (int i = 0; i < 2; ++i) {
                    const int px = x0 + i;
                    const double weight = (j ? dy : 1 - dy) * (i ? dx : 1 - dx);
                    for (int c = 0; c < channels; ++c)
                        sum[c] +=
                            weight * (row && px >= 0 && px < src.cols ? row[px * channels + c] : border);
                }
            }
            for (int c = 0; c < channels; ++c)
                dest[x * channels + c] = cv::saturate_cast<uchar>(sum[c]);
        }
    }
    return out;
}
} // namespace

Image flatten(const Image &image, cv::Vec3b background) {
    detail::check(image);
    if (image.channels() != 4)
        return image;
    Image out(image.size(), CV_8UC3);
    for (int y = 0; y < image.rows; ++y) {
        const auto *src = image.ptr<cv::Vec4b>(y);
        auto *dst = out.ptr<cv::Vec3b>(y);
        for (int x = 0; x < image.cols; ++x) {
            const int a = src[x][3];
            for (int c = 0; c < 3; ++c) {
                dst[x][c] = static_cast<uchar>((a * src[x][c] + (255 - a) * background[c] + 127) / 255);
            }
        }
    }
    return out;
}
Image mirror(const Image &image, Axis axis) {
    detail::check(image);
    Image out;
    switch (axis) {
    case Axis::horizontal:
        cv::flip(image, out, 1);
        break;
    case Axis::vertical:
        cv::flip(image, out, 0);
        break;
    default:
        throw std::invalid_argument("unknown mirror axis");
    }
    return out;
}
Image turn(const Image &image, int quarters) {
    detail::check(image);
    const int count = (quarters % 4 + 4) % 4;
    if (count == 0)
        return image;
    Image out;
    const int modes[] = {0, cv::ROTATE_90_CLOCKWISE, cv::ROTATE_180, cv::ROTATE_90_COUNTERCLOCKWISE};
    cv::rotate(image, out, modes[count]);
    return out;
}
Image orient(const Image &image, Orientation orientation) {
    detail::check(image);
    Image out;
    switch (orientation) {
    case Orientation::upright:
        return image;
    case Orientation::mirror_x:
        return mirror(image, Axis::horizontal);
    case Orientation::half_turn:
        return turn(image, 2);
    case Orientation::mirror_y:
        return mirror(image, Axis::vertical);
    case Orientation::transpose:
        cv::transpose(image, out);
        return out;
    case Orientation::clockwise:
        return turn(image, 1);
    case Orientation::transverse:
        cv::transpose(image, out);
        cv::flip(out, out, -1);
        return out;
    case Orientation::counterclockwise:
        return turn(image, -1);
    }
    throw std::invalid_argument("unknown EXIF orientation");
}
Image rotate(const Image &image, double degrees) {
    detail::check(image);
    if (!std::isfinite(degrees))
        throw std::invalid_argument("angle must be finite");
    degrees = std::remainder(degrees, 360.0);
    if (std::fmod(degrees, 90.0) == 0)
        return turn(image, static_cast<int>(degrees / 90));
    const auto center = cv::Point2f((image.cols - 1) * 0.5f, (image.rows - 1) * 0.5f);
    auto matrix = cv::getRotationMatrix2D(center, -degrees, 1);
    const double a = std::abs(matrix.at<double>(0, 0)), b = std::abs(matrix.at<double>(0, 1));
    cv::Size size(static_cast<int>(std::ceil(image.cols * a + image.rows * b)),
                  static_cast<int>(std::ceil(image.cols * b + image.rows * a)));
    detail::check_size(size.width, size.height);
    matrix.at<double>(0, 2) += (size.width - image.cols) * 0.5;
    matrix.at<double>(1, 2) += (size.height - image.rows) * 0.5;
    Image out;
    const uchar border = image.channels() == 4 ? 0 : 255;
    auto src = detail::resampling_input(alpha_space(image, true));
    if (std::max({src.rows, src.cols, size.width, size.height}) >= std::numeric_limits<short>::max())
        out = rotate_wide(src, matrix, size, border);
    else
        cv::warpAffine(src, out, matrix, size, cv::INTER_LINEAR, cv::BORDER_CONSTANT,
                       cv::Scalar::all(border));
    return alpha_space(out, false);
}
Image crop(const Image &image, cv::Rect region) {
    detail::check(image);
    if (region.width <= 0 || region.height <= 0 || region.x < 0 || region.y < 0 ||
        region.x > image.cols - region.width || region.y > image.rows - region.height)
        throw std::invalid_argument("crop must lie inside image");
    return image(region);
}
Image resize(const Image &image, cv::Size target) {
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
    target = cv::Size(static_cast<int>(w), static_cast<int>(h));
    if (target == image.size())
        return image;
    Image out;
    auto src = detail::resampling_input(alpha_space(image, true));
    const bool exact = src.cols % w == 0 && src.rows % h == 0;
    if (exact && (src.cols / w) * (src.rows / h) >= 4096)
        out = reduce_integer(src, target);
    else
        cv::resize(src, out, target, 0, 0,
                   w <= src.cols && h <= src.rows ? cv::INTER_AREA : cv::INTER_LINEAR);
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
