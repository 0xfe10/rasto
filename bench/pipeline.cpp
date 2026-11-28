#include <rasto/rasto.hpp>
#include <algorithm>
#include <array>
#include <chrono>
#include <iostream>

namespace {
using Clock = std::chrono::steady_clock;
template <class Operation> void measure(const char *name, Operation operation) {
    operation();
    std::array<double, 5> samples{};
    for (double &ms : samples) {
        const auto start = Clock::now();
        operation();
        ms = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    }
    std::sort(samples.begin(), samples.end());
    std::cout << "  " << name << " median " << samples[2] << " ms\n";
}
} // namespace
int main() {
    cv::setNumThreads(1);
    for (const cv::Size size : {cv::Size{576, 1000}, cv::Size{4000, 3000}}) {
        std::cout << size.width << "x" << size.height << '\n';
        rasto::Image source(size, CV_8UC1);
        for (int y = 0; y < size.height; ++y)
            for (int x = 0; x < size.width; ++x)
                source.ptr<uchar>(y)[x] = static_cast<uchar>(x % 256);
        auto jpeg = rasto::encode(source, rasto::Encoding::jpeg);
        measure("Floyd-Steinberg", [&] { rasto::dither(source, rasto::Diffusion::floyd_steinberg); });
        measure("JJN", [&] { rasto::dither(source, rasto::Diffusion::jarvis_judice_ninke); });
        measure("JPEG to 576-wide packed print", [&] {
            auto target = rasto::resize(rasto::decode(jpeg), {576, 0});
            rasto::pack_mono(rasto::print(target, rasto::PrintStyle::floyd_plus));
        });
    }
}
