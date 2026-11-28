#pragma once

#include <opencv2/core.hpp>

#include <cstddef>
#include <cstdint>
#include <vector>

namespace rasto {

// Interleaved Gray8, BGR8 or straight-alpha BGRA8. Row-strided views are accepted.
// Treat inputs as read-only: identity operations and crops may share their storage.
using Image = cv::Mat;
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

// Checks encoded dimensions before decoding. JPEG APP1 and PNG eXIf orientation
// are applied by default. Other metadata is discarded when encoding.
Image decode(const Bytes &bytes, bool orient = true);
Bytes encode(const Image &image, Encoding format, int jpeg_quality = 90);
Image orient(const Image &image, Orientation orientation);
Image flatten(const Image &image, cv::Vec3b background_bgr = {255, 255, 255});
Image mirror(const Image &image, Axis axis);
Image turn(const Image &image, int clockwise_quarters);
Image rotate(const Image &image, double clockwise_degrees);
Image crop(const Image &image, cv::Rect region);
// One zero dimension preserves aspect ratio. Both zero preserve the original size.
Image resize(const Image &image, cv::Size target);

struct Transform {
    cv::Size size{};
    int clockwise_quarters = 0;
    bool mirror_horizontal = false;
    bool mirror_vertical = false;
};
Image transform(const Image &image, const Transform &operation);

// Gray and print operations composite transparency onto white.
Image grayscale(const Image &image);
Image enhance_gray(const Image &image);
Image sharpen(const Image &image, Sharpen strength);
Image local_contrast(const Image &image, Contrast contrast = Contrast::normal);
Image scan_binary(const Image &image);
Image scan_enhance(const Image &image);
Image dither(const Image &image, Diffusion method);
Image print(const Image &image, PrintStyle style);

// Pack a binary Gray8 result (0 = black, 255 = white). Each row starts a new
// byte, MSB first, black = 1, padding bits = 0.
Bytes pack_mono(const Image &binary);

} // namespace rasto
