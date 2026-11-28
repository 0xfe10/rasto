#include "internal.hpp"
#include <opencv2/imgproc.hpp>
#include <algorithm>

namespace rasto {
Image grayscale(const Image &image) {
    detail::check(image);
    if (image.channels() == 1)
        return image;
    Image out;
    cv::cvtColor(flatten(image), out, cv::COLOR_BGR2GRAY);
    return out;
}
Image sharpen(const Image &image, Sharpen strength) {
    detail::check(image);
    // Sharpen visible color after compositing transparency onto paper white.
    Image src = flatten(image), result;
    cv::Mat kernel;
    switch (strength) {
    case Sharpen::light:
        kernel = (cv::Mat_<float>(3, 3) << 0, -1, 0, -1, 5, -1, 0, -1, 0);
        break;
    case Sharpen::strong:
        kernel = (cv::Mat_<float>(3, 3) << -1, -1, -1, -1, 9, -1, -1, -1, -1);
        break;
    default:
        throw std::invalid_argument("unknown sharpening strength");
    }
    cv::filter2D(src, result, -1, kernel, {-1, -1}, 0, cv::BORDER_REPLICATE | cv::BORDER_ISOLATED);
    return result;
}
Image local_contrast(const Image &image, Contrast contrast) {
    auto gray = grayscale(image);
    bool ink;
    switch (contrast) {
    case Contrast::normal:
        ink = false;
        break;
    case Contrast::ink:
        ink = true;
        break;
    default:
        throw std::invalid_argument("unknown contrast mode");
    }
    double low, high;
    cv::minMaxLoc(gray, &low, &high);
    if (low == high)
        return gray;
    // Tiny tiles have too few gray levels for useful local histograms.
    const int tiles = ink ? 10 : 8;
    const cv::Size grid{std::clamp(gray.cols / 16, 1, tiles), std::clamp(gray.rows / 16, 1, tiles)};
    Image out;
    cv::createCLAHE(ink ? 4.0 : 2.0, grid)->apply(gray.isSubmatrix() ? gray.clone() : gray, out);
    if (ink)
        cv::erode(out, out, cv::Mat());
    return out;
}
Image scan_binary(const Image &image) {
    auto gray = grayscale(image);
    Image out;
    cv::adaptiveThreshold(gray.isSubmatrix() ? gray.clone() : gray, out, 255,
                          cv::ADAPTIVE_THRESH_GAUSSIAN_C, cv::THRESH_BINARY, 55, 10);
    return out;
}
Image enhance_gray(const Image &image) { return sharpen(local_contrast(image), Sharpen::light); }
Image scan_enhance(const Image &image) {
    auto gray = grayscale(image);
    // Estimate uneven illumination on a reduced image. The large-radius blur
    // then costs much less on phone-camera images and avoids full-size float planes.
    Image background;
    // The 1x1 case also needs independent storage before the in-place blur.
    Image small = (gray.rows == 1 && gray.cols == 1)
                      ? gray.clone()
                      : resize(gray, {std::max(1, gray.cols / 8), std::max(1, gray.rows / 8)});
    cv::GaussianBlur(small, small, {0, 0}, 4.0, 4.0, cv::BORDER_REPLICATE);
    cv::resize(small, background, gray.size());
    Image normalized(gray.size(), CV_8U);
    for (int y = 0; y < gray.rows; ++y) {
        auto *dst = normalized.ptr<uchar>(y);
        const auto *src = gray.ptr<uchar>(y);
        const auto *light = background.ptr<uchar>(y);
        for (int x = 0; x < gray.cols; ++x)
            dst[x] = cv::saturate_cast<uchar>(src[x] * 235 / std::max(16, static_cast<int>(light[x])));
    }
    return enhance_gray(normalized);
}
} // namespace rasto
