#pragma once

#include "rasto.h"
#include <cstring>
#include <stdexcept>
#include <limits>
#include <array>
#include <memory>

#include <cstddef>
#include <cstdint>
#include <vector>

namespace rasto {

// Interleaved Gray8, BGR8 or straight-alpha BGRA8. Row-strided views are accepted.
// Treat inputs as read-only: crops may share their storage.
using uchar = std::uint8_t;
using Bgr = std::array<uchar, 3>;
struct Size {
    int width = 0, height = 0;
    bool empty() const { return width <= 0 || height <= 0; }
    bool operator==(Size s) const { return width == s.width && height == s.height; }
    bool operator!=(Size s) const { return !(*this == s); }
};
struct Rect {
    int x, y, width, height;
};

namespace detail {
inline void validate(int width, int height, int channels) {
    if (width <= 0 || height <= 0 || width > 65535 || height > 65535 ||
        std::int64_t(width) * height > 64 * 1024 * 1024)
        throw std::invalid_argument("image dimensions outside supported range");
    if (channels != 1 && channels != 3 && channels != 4)
        throw std::invalid_argument("expected gray, BGR or BGRA");
}
} // namespace detail
class Image {
    std::shared_ptr<uchar[]> owner;
    int components = 0;

  public:
    int rows = 0, cols = 0;
    std::size_t stride = 0;
    uchar *data = nullptr;

    Image() = default;
    // Without an external buffer, allocate tightly packed, uninitialized pixels.
    Image(int height, int width, int channels, uchar *external = nullptr, std::size_t pitch = 0)
        : components(channels), rows(height), cols(width), data(external) {
        detail::validate(width, height, channels);
        auto row = std::size_t(width) * channels;
        stride = pitch ? pitch : row;
        if (stride < row || stride > SIZE_MAX / height)
            throw std::invalid_argument("invalid row stride");
        if (!external) {
            owner.reset(new uchar[stride * rows]);
            data = owner.get();
        }
    }
    Image(Size size, int channels) : Image(size.height, size.width, channels) {}
    Size size() const { return {cols, rows}; }
    int channels() const { return components; }
    uchar *ptr(int y) { return data + y * stride; }
    const uchar *ptr(int y) const { return data + y * stride; }
    Image clone() const {
        Image copy(size(), channels());
        if (!data || stride < copy.stride || stride > SIZE_MAX / rows)
            throw std::invalid_argument("invalid image storage");
        for (int y = 0; y < rows; ++y)
            std::memcpy(copy.ptr(y), ptr(y), copy.stride);
        return copy;
    }
};
using Bytes = std::vector<std::uint8_t>;

enum class Encoding { png, jpeg };
enum class Orientation {
    upright = 1,
    mirror_x,
    half_turn,
    mirror_y,
    transpose,
    clockwise,
    transverse,
    counterclockwise
};
enum class Axis { horizontal, vertical };
enum class Sharpen { light, strong };
enum class Contrast { normal, ink };
enum class Diffusion { floyd_steinberg, jarvis_judice_ninke, sierra, stevenson_arce };
enum class PrintStyle { enhanced_jjn, tattoo, floyd_plus, sierra_gamma, copybook, dark_text };

struct Transform {
    Size size{};
    int clockwise_quarters = 0;
    bool mirror_horizontal = false;
    bool mirror_vertical = false;
};

namespace detail {
inline void check(rasto_status_v1 status) {
    if (status == RASTO_OK)
        return;
    if (status == RASTO_NO_MEMORY)
        throw std::bad_alloc();
    if (status == RASTO_INVALID)
        throw std::invalid_argument(rasto_v1_last_error());
    throw std::runtime_error(rasto_v1_last_error());
}
using Handle = std::unique_ptr<rasto_image_v1, decltype(&rasto_v1_image_free)>;
inline Handle input(const Image &image) {
    validate(image.cols, image.rows, image.channels());
    if (image.stride > SIZE_MAX / image.rows)
        throw std::invalid_argument("invalid row stride");
    rasto_image_v1 *raw = nullptr;
    check(rasto_v1_from_pixels(image.data, image.stride * image.rows, image.cols, image.rows,
                               image.channels(), image.stride, &raw));
    return Handle(raw, rasto_v1_image_free);
}
inline Image output(rasto_image_v1 *raw) {
    Handle handle(raw, rasto_v1_image_free);
    const uchar *data;
    int32_t w, h, c;
    std::size_t stride;
    check(rasto_v1_pixels(handle.get(), &data, &w, &h, &c, &stride));
    Image copy(h, w, c);
    for (int y = 0; y < h; ++y)
        std::memcpy(copy.ptr(y), data + y * stride, copy.stride);
    return copy;
}
inline Bytes bytes(rasto_bytes_v1 *raw) {
    std::unique_ptr<rasto_bytes_v1, decltype(&rasto_v1_bytes_free)> handle(raw, rasto_v1_bytes_free);
    auto data = rasto_v1_bytes_data(raw);
    return Bytes(data, data + rasto_v1_bytes_size(raw));
}
inline Image apply(const Image &image, int code, int a = 0, int b = 0, int c = 0, int d = 0,
                   double degrees = 0) {
    auto source = input(image);
    rasto_op_v1 op{code, a, b, c, d, degrees};
    rasto_image_v1 *raw = nullptr;
    check(rasto_v1_apply(source.get(), &op, 1, &raw));
    return output(raw);
}
} // namespace detail
inline Image decode(const Bytes &bytes, bool orient = true) {
    rasto_image_v1 *raw = nullptr;
    detail::check(rasto_v1_decode(bytes.data(), bytes.size(), orient, &raw));
    return detail::output(raw);
}
inline Bytes encode(const Image &image, Encoding format, int jpeg_quality = 90) {
    auto source = detail::input(image);
    rasto_bytes_v1 *raw = nullptr;
    int encoding = format == Encoding::png ? RASTO_PNG : format == Encoding::jpeg ? RASTO_JPEG : 0;
    detail::check(rasto_v1_encode(source.get(), encoding, jpeg_quality, &raw));
    return detail::bytes(raw);
}
inline Image crop(const Image &image, Rect region) {
    detail::validate(image.cols, image.rows, image.channels());
    if (!image.data || image.stride < std::size_t(image.cols) * image.channels() ||
        image.stride > SIZE_MAX / image.rows || region.width <= 0 || region.height <= 0 ||
        region.x < 0 || region.y < 0 || region.x > image.cols - region.width ||
        region.y > image.rows - region.height)
        throw std::invalid_argument("invalid crop");
    Image view = image;
    view.data += region.y * image.stride + region.x * image.channels();
    view.cols = region.width;
    view.rows = region.height;
    return view;
}
inline Image flatten(const Image &image, Bgr bgr = {255, 255, 255}) {
    return detail::apply(image, RASTO_FLATTEN, bgr[2], bgr[1], bgr[0]);
}
inline Image rotate(const Image &image, double degrees) {
    return detail::apply(image, RASTO_ROTATE, 0, 0, 0, 0, degrees);
}
inline Image resize(const Image &image, Size size) {
    return detail::apply(image, RASTO_RESIZE, size.width, size.height);
}
inline Image transform(const Image &image, const Transform &op) {
    return detail::apply(image, RASTO_TRANSFORM, op.size.width, op.size.height, op.clockwise_quarters,
                         op.mirror_horizontal + 2 * op.mirror_vertical);
}
inline Image orient(const Image &image, Orientation value) {
    return detail::apply(image, RASTO_ORIENT, static_cast<int>(value));
}
inline Image mirror(const Image &image, Axis value) {
    return detail::apply(image, RASTO_MIRROR, static_cast<int>(value));
}
inline Image turn(const Image &image, int value) {
    return detail::apply(image, RASTO_TURN, static_cast<int>(value));
}
inline Image sharpen(const Image &image, Sharpen value) {
    return detail::apply(image, RASTO_SHARPEN, static_cast<int>(value));
}
inline Image local_contrast(const Image &image, Contrast value = Contrast::normal) {
    return detail::apply(image, RASTO_CONTRAST, static_cast<int>(value));
}
inline Image dither(const Image &image, Diffusion value) {
    return detail::apply(image, RASTO_DITHER, static_cast<int>(value));
}
inline Image print(const Image &image, PrintStyle value) {
    return detail::apply(image, RASTO_PRINT, static_cast<int>(value));
}
inline Image grayscale(const Image &image) { return detail::apply(image, RASTO_GRAYSCALE); }
inline Image enhance_gray(const Image &image) { return detail::apply(image, RASTO_ENHANCE_GRAY); }
inline Image scan_binary(const Image &image) { return detail::apply(image, RASTO_SCAN_BINARY); }
inline Image scan_enhance(const Image &image) { return detail::apply(image, RASTO_SCAN_ENHANCE); }
inline Bytes pack_mono(const Image &binary) {
    auto source = detail::input(binary);
    rasto_bytes_v1 *raw = nullptr;
    detail::check(rasto_v1_pack(source.get(), &raw));
    return detail::bytes(raw);
}
} // namespace rasto
