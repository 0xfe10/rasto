#include <rasto/rasto.h>
#include <cstdlib>
#include <initializer_list>
#include <iostream>
#include <memory>
#include <vector>

namespace {
using Image = std::unique_ptr<rasto_image_v1, decltype(&rasto_v1_image_free)>;
using Bytes = std::unique_ptr<rasto_bytes_v1, decltype(&rasto_v1_bytes_free)>;

void check(rasto_status_v1 status) {
    if (status != RASTO_OK) {
        std::cerr << rasto_v1_last_error() << '\n';
        std::exit(EXIT_FAILURE);
    }
}

void hex(const uint8_t *data, size_t size) {
    constexpr char digits[] = "0123456789abcdef";
    for (size_t i = 0; i < size; ++i)
        std::cout << digits[data[i] >> 4] << digits[data[i] & 15];
}

void pixels(const rasto_image_v1 *image) {
    const uint8_t *data;
    int32_t width, height, channels;
    size_t stride;
    check(rasto_v1_pixels(image, &data, &width, &height, &channels, &stride));
    std::cout << "{\"width\":" << width << ",\"height\":" << height
              << ",\"channels\":" << channels << ",\"bytes\":\"";
    for (int32_t y = 0; y < height; ++y)
        hex(data + y * stride, width * channels);
    std::cout << "\"}";
}

void encoded(const rasto_image_v1 *image, int format) {
    rasto_bytes_v1 *handle;
    check(rasto_v1_encode(image, format, 83, &handle));
    const Bytes bytes(handle, rasto_v1_bytes_free);
    const auto *data = rasto_v1_bytes_data(bytes.get());
    const auto size = rasto_v1_bytes_size(bytes.get());
    std::cout << "{\"bytes\":\"";
    hex(data, size);
    rasto_image_v1 *decoded;
    check(rasto_v1_decode(data, size, 1, &decoded));
    const Image copy(decoded, rasto_v1_image_free);
    std::cout << "\",\"decoded\":";
    pixels(copy.get());
    std::cout << '}';
}

void sample(const rasto_image_v1 *source, const char *name,
            std::initializer_list<rasto_op_v1> ops, bool pack = false) {
    rasto_image_v1 *applied;
    check(rasto_v1_apply(source, ops.begin(), ops.size(), &applied));
    const Image image(applied, rasto_v1_image_free);
    std::cout << ",{\"name\":\"" << name << "\",\"ops\":[";
    const char *separator = "";
    for (const auto &op : ops) {
        std::cout << separator << '[' << op.code << ',' << op.a << ',' << op.b << ','
                  << op.c << ',' << op.d << ',' << op.degrees << ']';
        separator = ",";
    }
    std::cout << "],\"pixels\":";
    pixels(image.get());
    if (pack) {
        rasto_bytes_v1 *handle;
        check(rasto_v1_pack(image.get(), &handle));
        const Bytes bytes(handle, rasto_v1_bytes_free);
        std::cout << ",\"packed\":\"";
        hex(rasto_v1_bytes_data(bytes.get()), rasto_v1_bytes_size(bytes.get()));
        std::cout << '"';
    }
    std::cout << '}';
}

void fixture(int width, int height, int channels, uint32_t seed) {
    const int stride = width * channels + 5;
    std::vector<uint8_t> input(stride * height, 0xEE);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            for (int c = 0; c < channels; ++c) {
                seed = 1664525 * seed + 1013904223;
                input[y * stride + x * channels + c] = static_cast<uint8_t>((seed >> 24) + x + 3 * y);
            }
        }
    }
    rasto_image_v1 *handle;
    check(rasto_v1_from_pixels(input.data(), input.size(), width, height, channels, stride, &handle));
    const Image source(handle, rasto_v1_image_free);
    std::cout << "{\"input\":{\"width\":" << width << ",\"height\":" << height
              << ",\"channels\":" << channels << ",\"stride\":" << stride << ",\"bytes\":\"";
    hex(input.data(), input.size());
    std::cout << "\"},\"png\":";
    encoded(source.get(), RASTO_PNG);
    std::cout << ",\"jpeg\":";
    encoded(source.get(), RASTO_JPEG);
    std::cout << ",\"cases\":[{\"name\":\"identity\",\"ops\":[],\"pixels\":";
    pixels(source.get());
    std::cout << '}';
    sample(source.get(), "mirror-horizontal", {{RASTO_MIRROR}});
    sample(source.get(), "mirror-vertical", {{RASTO_MIRROR, 1}});
    sample(source.get(), "rotate", {{RASTO_ROTATE, 0, 0, 0, 0, -31.75}});
    sample(source.get(), "turn", {{RASTO_TURN, -1}});
    sample(source.get(), "crop", {{RASTO_CROP, 3, 5, 33, 19}});
    sample(source.get(), "upscale", {{RASTO_RESIZE, 217, 143}});
    sample(source.get(), "mixed-resize", {{RASTO_RESIZE, 200, 55}});
    sample(source.get(), "downscale", {{RASTO_RESIZE, 51, 39}});
    sample(source.get(), "integer-resize", {{RASTO_CROP, 0, 0, 80, 60}, {RASTO_RESIZE, 40, 20}});
    for (int i = 1; i <= 8; ++i)
        sample(source.get(), "orientation", {{RASTO_ORIENT, i}});
    sample(source.get(), "matte", {{RASTO_FLATTEN, 99, 170, 221}});
    sample(source.get(), "transform", {{RASTO_TRANSFORM, 57, 0, 1, 3}});
    sample(source.get(), "sharpen-light", {{RASTO_SHARPEN}});
    sample(source.get(), "sharpen-strong", {{RASTO_SHARPEN, 1}});
    sample(source.get(), "contrast-normal", {{RASTO_CONTRAST}});
    sample(source.get(), "contrast-ink", {{RASTO_CONTRAST, 1}});
    sample(source.get(), "scan-binary", {{RASTO_SCAN_BINARY}}, true);
    sample(source.get(), "enhance-gray", {{RASTO_ENHANCE_GRAY}});
    sample(source.get(), "scan-enhance", {{RASTO_SCAN_ENHANCE}});
    sample(source.get(), "grayscale", {{RASTO_GRAYSCALE}});
    for (int i = 0; i != 4; ++i)
        sample(source.get(), "diffusion", {{RASTO_DITHER, i}}, true);
    for (int i = 0; i != 6; ++i)
        sample(source.get(), "print", {{RASTO_PRINT, i}}, true);
    sample(source.get(), "crop-to-print",
           {{RASTO_CROP, 2, 3, 73, 65}, {RASTO_RESIZE, 47}, {RASTO_SCAN_ENHANCE}, {RASTO_PRINT, 5}}, true);
    std::cout << "]}";
}
} // namespace

int main() {
    std::cout << '[';
    fixture(131, 97, 1, 1234);
    std::cout << ',';
    fixture(157, 109, 3, 5678);
    std::cout << ',';
    fixture(177, 163, 4, 9012);
    std::cout << "]\n";
}
