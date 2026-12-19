#include <rasto/rasto.hpp>
#include <algorithm>
#include <array>
#include <cstring>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <thread>

namespace {
using namespace rasto;
void require(bool ok, const char *what) {
    if (!ok)
        throw std::runtime_error(what);
}
bool equal(const Image &a, const Image &b) {
    if (a.size() != b.size() || a.channels() != b.channels())
        return false;
    for (int y = 0; y < a.rows; ++y)
        if (std::memcmp(a.ptr(y), b.ptr(y), a.cols * a.channels()))
            return false;
    return true;
}
Image gray(int height, int width, Bytes values) {
    require(values.size() == size_t(height * width), "fixture size");
    return Image(height, width, 1, values.data()).clone();
}
Image solid(int height, int width, int value) {
    Image image(height, width, 1);
    std::memset(image.data, value, height * width);
    return image;
}
template <class F> void rejects(F fn) {
    try {
        fn();
    } catch (const std::invalid_argument &) {
        return;
    }
    throw std::runtime_error("expected invalid_argument");
}
Image fixture() {
    Image image(5, 9, 1);
    for (int y = 0; y < image.rows; ++y)
        for (int x = 0; x < image.cols; ++x)
            image.ptr(y)[x] = static_cast<uchar>((x * 39 + y * 21 + x * y * 5) % 256);
    return image;
}
Image strided(const Image &src) {
    Image parent(src.rows + 4, src.cols + 4, src.channels());
    std::memset(parent.data, 199, parent.rows * parent.stride);
    auto region = crop(parent, {2, 2, src.cols, src.rows});
    for (int y = 0; y < src.rows; ++y)
        std::memcpy(region.ptr(y), src.ptr(y), src.cols * src.channels());
    return region;
}
// Captured from b2d0fef on the pinned 4.13 parity build.
void parity() {
    auto src = fixture();
    require(equal(resize(src, {4, 3}), gray(3, 4, {36, 127, 184, 70, 75, 172, 105, 145, 114, 115, 111, 169})),
            "resize(src,{4,3}) parity");
    require(equal(resize(src, {10, 6}),
                  gray(6, 10, {0,   33,  68,  103, 138, 173, 208, 180, 23,  56,  16,  52,  91,  129, 167,
                               206, 177, 75,  65,  102, 33,  73,  115, 158, 200, 175, 97,  70,  113, 152,
                               51,  94,  140, 186, 173, 104, 68,  114, 160, 203, 68,  115, 165, 173, 95,
                               58,  108, 157, 198, 190, 84,  134, 187, 74,  37,  90,  143, 197, 211, 44})),
            "resize(src,{10,6}) parity");
    require(equal(rotate(src, 17),
                  gray(8, 11, {255, 223, 121, 202, 255, 255, 255, 255, 255, 255, 255, 255, 151, 27,  58,
                               106, 176, 227, 253, 255, 255, 255, 255, 91,  62,  98,  130, 161, 189, 215,
                               175, 164, 243, 243, 58,  102, 140, 178, 211, 197, 85,  67,  64,  182, 190,
                               95,  142, 181, 190, 124, 44,  78,  106, 135, 246, 244, 201, 201, 102, 60,
                               66,  106, 141, 177, 210, 255, 255, 255, 255, 248, 191, 167, 172, 211, 171,
                               229, 255, 255, 255, 255, 255, 255, 255, 255, 251, 153, 228, 255})),
            "rotate(src,17) parity");
    require(equal(sharpen(src, Sharpen::strong),
                  gray(5, 9, {0,   0, 0,   9,   33,  255, 255, 0,   0,   0, 65,  109, 153, 255, 255,
                              0,   0, 249, 0,   91,  140, 255, 255, 0,   0, 129, 255, 0,   117, 255,
                              255, 0, 0,   131, 255, 255, 0,   221, 255, 0, 0,   255, 255, 255, 0})),
            "sharpen(src,Sharpen::strong) parity");
    require(equal(print(src, PrintStyle::sierra_gamma),
                  gray(5, 9, {0,   0, 0,   255, 255, 255, 255, 0,   0,   0, 0,   255, 255, 255, 255,
                              0,   0, 255, 0,   255, 255, 0,   255, 0,   0, 255, 255, 0,   255, 255,
                              255, 0, 0,   255, 255, 255, 0,   255, 255, 0, 0,   255, 255, 255, 0})),
            "print(src,PrintStyle::sierra_gamma) parity");
    require(equal(decode(encode(src, Encoding::jpeg, 95)),
                  gray(5, 9, {0,   40, 81,  114, 156, 195, 234, 16,  56,  21, 63,  103, 157, 195, 242,
                              33,  71, 117, 43,  91,  143, 188, 237, 29,  77, 131, 178, 61,  117, 170,
                              225, 24, 81,  130, 185, 239, 86,  143, 200, 5,  63,  119, 178, 244, 44})),
            "decode(encode(src,Encoding::jpeg,95)) parity");
}
void geometry() {
    const Image g = gray(2, 3, {1, 2, 3, 4, 5, 6});
    const std::array<std::string, 8> expected = {"123456", "321654", "654321", "456123",
                                                 "142536", "415263", "635241", "362514"};
    for (int i = 1; i <= 8; ++i) {
        auto result = orient(g, static_cast<Orientation>(i));
        require(result.size() == (i < 5 ? Size{3, 2} : Size{2, 3}), "oriented size");
        std::string digits;
        for (auto p : Bytes(result.data, result.data + result.rows * result.cols))
            digits += static_cast<char>('0' + p);
        require(digits == expected[i - 1], "orientation pixels");
    }
    require(equal(turn(g, -1), rotate(g, -450)), "negative rotation");
    require(equal(rotate(g, 0), g), "zero rotation");
    require(rotate(g, 45).size() == Size{4, 4}, "expanded rotation");
    auto roi = crop(strided(g), {1, 0, 2, 2});
    require(roi.stride > size_t(roi.cols) && roi.ptr(1)[1] == 6, "owned strided crop");
    require(resize(g, {6, 0}).size() == Size{6, 4}, "resize by width");
    require(resize(g, {0, 4}).size() == Size{6, 4}, "resize by height");
    require(
        equal(transform(g, {{6, 4}, 1, true, false}), mirror(turn(resize(g, {6, 4}), 1), Axis::horizontal)),
        "transform order");
    rejects([&] { crop(g, {2, 0, 2, 2}); });
    rejects([&] { resize(g, {std::numeric_limits<int>::max(), 1}); });
    rejects([&] { rotate(g, std::numeric_limits<double>::infinity()); });
    rejects([&] { grayscale(Image(1, 1, 2)); });
    rejects([] { grayscale({}); });
    Image rgba(1, 2, 4);
    const uchar transparent[] = {255, 0, 0, 0, 0, 0, 255, 255};
    std::memcpy(rgba.data, transparent, 8);
    require(!std::memcmp(flatten(rgba).data, Bgr{255, 255, 255}.data(), 3), "white matte");
    auto reduced = resize(rgba, {1, 1});
    auto edge = reduced.data;
    require(edge[0] == 0 && edge[2] >= 254 && edge[3] == 128, "alpha interpolation");
}
void resampling_boundaries() {
    // Block means can exceed the signed 32-bit sum even for a one-channel image.
    Image field = solid(4096, 4096, 255);
    require(resize(field, {1, 1}).ptr(0)[0] == 255, "large white block mean");
    std::memset(field.data, 0, 2048 * field.stride);
    require(resize(field, {1, 1}).ptr(0)[0] == 128, "large mixed block mean");
    Image color(128, 128, 3);
    const Bgr pixel{3, 101, 251};
    for (int i = 0; i < 128 * 128; ++i)
        std::memcpy(color.data + i * 3, pixel.data(), 3);
    require(!std::memcmp(resize(strided(color), {2, 2}).ptr(1) + 3, pixel.data(), 3), "area channel means");

    uchar sample = 42;
    Image wide_pitch(1, 1, 1, &sample, std::size_t(std::numeric_limits<int>::max()) + 1);
    require(resize(wide_pitch, {2, 1}).ptr(0)[1] == 42, "oversized individual stride");
    rejects([&] { Image(2, 1, 1, &sample, SIZE_MAX); });
    require(equal(resize(strided(fixture()), {3, 1}), resize(fixture(), {3, 1})), "padded row reduction");

    Image strip = solid(3, 40001, 0);
    auto rotated = rotate(strip, 0.01);
    require(rotated.ptr(0)[1000] == 47 && rotated.ptr(1)[6000] == 14 && rotated.ptr(4)[26000] == 140 &&
                rotated.ptr(9)[36000] == 180,
            "wide affine fractional edges");
    require(rotated.cols >= strip.cols && rotated.rows > strip.rows, "wide affine bounds");
    require(rotated.ptr(rotated.rows / 2)[rotated.cols / 2] == 0 && rotated.ptr(0)[rotated.cols - 1] == 255,
            "wide affine center and border");
}
void codecs() {
    // One Adobe YCCK pixel (ImageMagick, #40a0c0, CMYK, quality 100).
    const Bytes cmyk = {
        255, 216, 255, 238, 0,   14, 65, 100, 111, 98,  101, 0,   100, 0,   0,   0,   0,   2,   255, 219, 0,
        67,  0,   1,   1,   1,   1,  1,  1,   1,   1,   1,   1,   1,   1,   1,   1,   1,   1,   1,   1,   1,
        1,   1,   1,   1,   1,   1,  1,  1,   1,   1,   1,   1,   1,   1,   1,   1,   1,   1,   1,   1,   1,
        1,   1,   1,   1,   1,   1,  1,  1,   1,   1,   1,   1,   1,   1,   1,   1,   1,   1,   1,   1,   1,
        1,   1,   1,   255, 219, 0,  67, 1,   1,   1,   1,   1,   1,   1,   1,   1,   1,   1,   1,   1,   1,
        1,   1,   1,   1,   1,   1,  1,  1,   1,   1,   1,   1,   1,   1,   1,   1,   1,   1,   1,   1,   1,
        1,   1,   1,   1,   1,   1,  1,  1,   1,   1,   1,   1,   1,   1,   1,   1,   1,   1,   1,   1,   1,
        1,   1,   1,   1,   1,   1,  1,  1,   1,   255, 192, 0,   20,  8,   0,   1,   0,   1,   4,   1,   17,
        0,   2,   17,  1,   3,   17, 1,  4,   17,  0,   255, 196, 0,   21,  0,   1,   1,   0,   0,   0,   0,
        0,   0,   0,   0,   0,   0,  0,  0,   0,   0,   9,   10,  255, 196, 0,   20,  16,  1,   0,   0,   0,
        0,   0,   0,   0,   0,   0,  0,  0,   0,   0,   0,   0,   0,   255, 196, 0,   21,  1,   1,   1,   0,
        0,   0,   0,   0,   0,   0,  0,  0,   0,   0,   0,   0,   0,   9,   10,  255, 196, 0,   20,  17,  1,
        0,   0,   0,   0,   0,   0,  0,  0,   0,   0,   0,   0,   0,   0,   0,   0,   255, 218, 0,   14,  4,
        1,   0,   2,   17,  3,   17, 4,  0,   0,   63,  0,   21,  197, 58,  134, 20,  0,   255, 217};
    auto color = decode(cmyk);
    require(color.channels() == 3 && !std::memcmp(color.data, Bgr{192, 161, 66}.data(), 3),
            "CMYK JPEG conversion");
    auto src = strided(fixture());
    require(equal(decode(encode(src, Encoding::png)), src), "PNG exact roundtrip");
    Image rgba(3, 4, 4);
    for (int i = 0; i < 48; ++i)
        rgba.data[i] = i * 17;
    require(encode(rgba, Encoding::jpeg) == encode(flatten(rgba), Encoding::jpeg), "JPEG white matte");
    require(equal(decode(encode(rgba, Encoding::png)), rgba), "PNG alpha");
    Image noisy(128, 128, 3);
    for (int i = 0; i < 128 * 128 * 3; ++i)
        noisy.data[i] = static_cast<uchar>(i * 73 + i / 7);
    auto high = encode(noisy, Encoding::jpeg, 100);
    require(high.size() > 4096 && high.size() > encode(noisy, Encoding::jpeg, 10).size(),
            "JPEG quality and buffer growth");
    require(decode(high).size() == noisy.size(), "large JPEG roundtrip");
    auto corrupt = encode(src, Encoding::png);
    corrupt[29] ^= 1;
    rejects([&] { decode(corrupt); });
    rejects([] { decode({0xff, 0xd8, 0xff, 0xc0, 0, 8, 8, 0, 1, 0, 1, 0, 0xff, 0xd9}); });
    auto data = encode(src, Encoding::jpeg, 95);
    auto plain = decode(data, false);
    require(plain.size() == src.size() && plain.channels() == 1, "JPEG decoded format");
    // APP1, little-endian TIFF, one orientation entry, clockwise.
    Bytes segment = {0xff, 0xe1, 0,    34, 'E', 'x', 'i', 'f', 0, 0, 'I', 'I', 42, 0, 8, 0, 0, 0,
                     1,    0,    0x12, 1,  3,   0,   1,   0,   0, 0, 6,   0,   0,  0, 0, 0, 0, 0};
    data.insert(data.begin() + 2, segment.begin(), segment.end());
    require(equal(decode(data), turn(plain, 1)) && equal(decode(data, false), plain), "JPEG EXIF");
    rejects([] { decode({0xff, 0xd8, 0xff, 0xe1, 0xff, 0xff}); });
    // Independently encoded 3x2 grayscale PNG with big-endian eXIf orientation 6.
    const Bytes png_exif = {137, 80,  78,  71,  13,  10,  26,  10, 0,   0,  0,  13,  73, 72,  68, 82,
                            0,   0,   0,   3,   0,   0,   0,   2,  8,   0,  0,  0,   0,  184, 31, 57,
                            198, 0,   0,   0,   26,  101, 88,  73, 102, 77, 77, 0,   42, 0,   0,  0,
                            8,   0,   1,   1,   18,  0,   3,   0,  0,   0,  1,  0,   6,  0,   0,  0,
                            0,   0,   0,   214, 103, 75,  105, 0,  0,   0,  16, 73,  68, 65,  84, 120,
                            156, 99,  96,  100, 98,  102, 96,  97, 101, 3,  0,  0,   70, 0,   22, 119,
                            245, 200, 127, 0,   0,   0,   0,   73, 69,  78, 68, 174, 66, 96,  130};
    const Image pixels = gray(2, 3, {1, 2, 3, 4, 5, 6});
    auto linear = png_exif;
    // gAMA=1.0 describes the pixels but must not change their stored values.
    linear.insert(linear.begin() + 33, {0, 0, 0, 4, 103, 65, 77, 65, 0, 1, 134, 160, 49, 232, 150, 95});
    require(equal(decode(linear, false), pixels), "PNG gamma metadata");
    require(equal(decode(png_exif), turn(pixels, 1)) && equal(decode(png_exif, false), pixels), "PNG EXIF");
    rejects([] { decode({1, 2, 3}); });
    auto huge = encode(src, Encoding::png);
    std::fill(huge.begin() + 16, huge.begin() + 20, 0xff);
    rejects([&] { decode(huge); });
    rejects([&] { encode(src, Encoding::jpeg, -1); });
}
void diffusion() {
    const std::array<const char *, 4> pixels = {
        "000101100001011001010110011011100101001001110", "000111100000111001001110001011100111011000110",
        "000111100000111001011110001001100111011000110", "000011100001111000001110011001100011011000110"};
    auto src = strided(fixture());
    for (int i = 0; i < 4; ++i) {
        auto method = static_cast<Diffusion>(i);
        auto out = dither(src, method);
        std::string actual;
        for (auto p : Bytes(out.data, out.data + out.rows * out.cols))
            actual += p == 255 ? '1' : p == 0 ? '0' : '?';
        require(actual == pixels[i], "diffusion pixels");
        for (int v : {0, 255}) {
            Image narrow = solid(8, 1, v);
            require(equal(dither(narrow, method), narrow), "solid narrow image");
        }
    }
    Image binary =
        gray(2, 9, {0, 255, 0, 255, 255, 255, 255, 0, 0, 255, 255, 255, 255, 255, 255, 255, 255, 0});
    require(pack_mono(strided(binary)) == Bytes{0xa1, 0x80, 0, 0x80}, "packed rows");
    rejects([&] { pack_mono(src); });
}
void effects() {
    auto src = fixture(), view = strided(src), original = view.clone();
    auto compare = [&](auto effect) {
        auto output = effect(view);
        require(equal(output, effect(src)) && output.channels() == 1 && output.size() == src.size(),
                "ROI effect differs from standalone image");
        require(equal(view, original), "input was modified");
    };
    compare(enhance_gray);
    compare(scan_binary);
    compare(scan_enhance);
    compare([](const Image &i) { return sharpen(i, Sharpen::strong); });
    compare([](const Image &i) { return sharpen(i, Sharpen::light); });
    compare([](const Image &i) { return local_contrast(i, Contrast::normal); });
    compare([](const Image &i) { return local_contrast(i, Contrast::ink); });
    Image one = solid(1, 1, 255);
    require(scan_binary(one).ptr(0)[0] == 255, "scan a single white pixel");
    for (int i = 0; i < 6; ++i) {
        auto effect = [i](const Image &in) { return print(in, static_cast<PrintStyle>(i)); };
        compare(effect);
        for (int value : {0, 255}) {
            Image solid = ::solid(3, 4, value);
            require(equal(effect(solid), solid), "print preserves blank and solid ink");
        }
        require(!pack_mono(effect(src)).empty(), "print yields binary pixels");
    }
}
} // namespace
int main() {
    try {
        require(rasto_v1_apply(nullptr, nullptr, 0, nullptr) == RASTO_INVALID, "missing output");
        const std::string diagnostic = rasto_v1_last_error();
        bool isolated = false;
        std::thread worker([&] {
            rasto_image_v1 *image = nullptr;
            isolated = !*rasto_v1_last_error() &&
                       rasto_v1_decode(nullptr, 0, 0, &image) == RASTO_INVALID &&
                       *rasto_v1_last_error() && diagnostic != rasto_v1_last_error();
        });
        worker.join();
        require(isolated && diagnostic == rasto_v1_last_error(), "thread-local diagnostics");
        parity();
        geometry();
        resampling_boundaries();
        codecs();
        diffusion();
        effects();
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
