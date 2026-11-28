#include <rasto/rasto.hpp>
#include "../src/internal.hpp"
#include <algorithm>
#include <array>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>

namespace {
using namespace rasto;
void require(bool ok, const char *what) {
    if (!ok)
        throw std::runtime_error(what);
}
bool equal(const Image &a, const Image &b) {
    return a.size() == b.size() && a.type() == b.type() && cv::norm(a, b, cv::NORM_INF) == 0;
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
    Image image(5, 9, CV_8U);
    for (int y = 0; y < image.rows; ++y)
        for (int x = 0; x < image.cols; ++x)
            image.at<uchar>(y, x) = static_cast<uchar>((x * 39 + y * 21 + x * y * 5) % 256);
    return image;
}
Image strided(const Image &src) {
    Image parent(src.rows + 4, src.cols + 4, src.type(), cv::Scalar::all(199));
    auto region = parent(cv::Rect(2, 2, src.cols, src.rows));
    src.copyTo(region);
    return region;
}
void geometry() {
    const Image g = (cv::Mat_<uchar>(2, 3) << 1, 2, 3, 4, 5, 6);
    const std::array<std::string, 8> expected = {"123456", "321654", "654321", "456123",
                                                 "142536", "415263", "635241", "362514"};
    for (int i = 1; i <= 8; ++i) {
        auto result = orient(g, static_cast<Orientation>(i));
        require(result.size() == (i < 5 ? cv::Size(3, 2) : cv::Size(2, 3)), "oriented size");
        std::string digits;
        for (auto p : cv::Mat_<uchar>(result))
            digits += static_cast<char>('0' + p);
        require(digits == expected[i - 1], "orientation pixels");
    }
    require(equal(turn(g, -1), rotate(g, -450)), "negative rotation");
    require(equal(rotate(g, 0), g), "zero rotation");
    require(rotate(g, 45).size() == cv::Size(4, 4), "expanded rotation");
    auto roi = crop(strided(g), {1, 0, 2, 2});
    require(!roi.isContinuous() && roi.at<uchar>(1, 1) == 6, "owned strided crop");
    require(resize(g, {6, 0}).size() == cv::Size(6, 4), "resize by width");
    require(resize(g, {0, 4}).size() == cv::Size(6, 4), "resize by height");
    require(equal(transform(g, {{6, 4}, 1, true, false}),
                  mirror(turn(resize(g, {6, 4}), 1), Axis::horizontal)),
            "transform order");
    rejects([&] { crop(g, {2, 0, 2, 2}); });
    rejects([&] { resize(g, {std::numeric_limits<int>::max(), 1}); });
    rejects([&] { rotate(g, std::numeric_limits<double>::infinity()); });
    rejects([&] { grayscale(Image(1, 1, CV_32F)); });
    rejects([] { grayscale({}); });
    Image rgba(1, 2, CV_8UC4);
    rgba.at<cv::Vec4b>(0, 0) = {255, 0, 0, 0};
    rgba.at<cv::Vec4b>(0, 1) = {0, 0, 255, 255};
    require(flatten(rgba).at<cv::Vec3b>(0, 0) == cv::Vec3b(255, 255, 255), "white matte");
    auto edge = resize(rgba, {1, 1}).at<cv::Vec4b>(0, 0);
    require(edge[0] == 0 && edge[2] >= 254 && edge[3] == 128, "alpha interpolation");
}
void resampling_boundaries() {
    // Block means can exceed the signed 32-bit sum even for a one-channel image.
    Image field(4096, 4096, CV_8U, cv::Scalar(255));
    require(resize(field, {1, 1}).at<uchar>(0, 0) == 255, "large white block mean");
    field.rowRange(0, 2048).setTo(0);
    require(resize(field, {1, 1}).at<uchar>(0, 0) == 128, "large mixed block mean");
    Image color(128, 128, CV_8UC3, cv::Scalar(3, 101, 251));
    require(resize(strided(color), {2, 2}).at<cv::Vec3b>(1, 1) == cv::Vec3b(3, 101, 251),
            "area channel means");

    const std::size_t limit = std::numeric_limits<int>::max();
    require(detail::needs_compact_rows(limit, 8, 2), "span exceeds narrow offsets");
    require(!detail::needs_compact_rows(limit - 8, 8, 2), "span fits narrow offsets");
    require(detail::needs_compact_rows(limit + 1, 8, 1), "oversized individual stride");
    require(equal(resize(strided(fixture()), {3, 1}), resize(fixture(), {3, 1})),
            "padded row reduction");

    Image strip(3, 40001, CV_8U, cv::Scalar(0));
    auto rotated = rotate(strip, 0.01);
    require(rotated.cols >= strip.cols && rotated.rows > strip.rows, "wide affine bounds");
    require(rotated.at<uchar>(rotated.rows / 2, rotated.cols / 2) == 0 &&
                rotated.at<uchar>(0, rotated.cols - 1) == 255,
            "wide affine center and border");
}
void codecs() {
    auto src = strided(fixture());
    require(equal(decode(encode(src, Encoding::png)), src), "PNG exact roundtrip");
    Image rgba(3, 4, CV_8UC4, cv::Scalar(20, 97, 33, 75));
    require(equal(decode(encode(rgba, Encoding::png)), rgba), "PNG alpha");
    auto data = encode(src, Encoding::jpeg, 95);
    auto plain = decode(data, false);
    require(plain.size() == src.size() && plain.type() == CV_8U, "JPEG decoded format");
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
    const Image pixels = (cv::Mat_<uchar>(2, 3) << 1, 2, 3, 4, 5, 6);
    require(equal(decode(png_exif), turn(pixels, 1)) && equal(decode(png_exif, false), pixels),
            "PNG EXIF");
    rejects([] { decode({1, 2, 3}); });
    auto huge = encode(src, Encoding::png);
    std::fill(huge.begin() + 16, huge.begin() + 20, 0xff);
    rejects([&] { decode(huge); });
    rejects([&] { encode(src, Encoding::jpeg, -1); });
}
void diffusion() {
    const std::array<const char *, 4> pixels = {"000101100001011001010110011011100101001001110",
                                                "000111100000111001001110001011100111011000110",
                                                "000111100000111001011110001001100111011000110",
                                                "000011100001111000001110011001100011011000110"};
    auto src = strided(fixture());
    for (int i = 0; i < 4; ++i) {
        auto method = static_cast<Diffusion>(i);
        auto out = dither(src, method);
        std::string actual;
        for (auto p : cv::Mat_<uchar>(out))
            actual += p == 255 ? '1' : p == 0 ? '0' : '?';
        require(actual == pixels[i], "diffusion pixels");
        for (int v : {0, 255}) {
            Image narrow(8, 1, CV_8U, cv::Scalar(v));
            require(equal(dither(narrow, method), narrow), "solid narrow image");
        }
    }
    Image binary = (cv::Mat_<uchar>(2, 9) << 0, 255, 0, 255, 255, 255, 255, 0, 0, 255, 255, 255, 255,
                    255, 255, 255, 255, 0);
    require(pack_mono(strided(binary)) == Bytes{0xa1, 0x80, 0, 0x80}, "packed rows");
    rejects([&] { pack_mono(src); });
}
void effects() {
    auto src = fixture(), view = strided(src), original = view.clone();
    auto compare = [&](auto effect) {
        auto output = effect(view);
        require(equal(output, effect(src)) && output.type() == CV_8U && output.size() == src.size(),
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
    Image one(1, 1, CV_8U, cv::Scalar(255));
    require(scan_binary(one).at<uchar>(0, 0) == 255, "scan a single white pixel");
    for (int i = 0; i < 6; ++i) {
        auto effect = [i](const Image &in) { return print(in, static_cast<PrintStyle>(i)); };
        compare(effect);
        for (int value : {0, 255}) {
            Image solid(3, 4, CV_8U, cv::Scalar(value));
            require(equal(effect(solid), solid), "print preserves blank and solid ink");
        }
        require(!pack_mono(effect(src)).empty(), "print yields binary pixels");
    }
}
} // namespace
int main() {
    try {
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
