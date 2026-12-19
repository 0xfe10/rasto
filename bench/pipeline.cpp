#include <rasto/rasto.hpp>
#include <algorithm>
#include <array>
#include <chrono>
#include <iostream>
#include <fstream>
#include <iterator>
#include <string>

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
int main(int argc, char **argv) {
    if (argc == 3 && std::string(argv[1]) == "--fixture") {
        rasto::Image image(1800, 1200, 3);
        std::uint32_t seed = 8;
        for (int y = 0; y < image.rows; ++y) {
            for (int x = 0; x < image.cols; ++x) {
                for (int c = 0; c < 3; ++c) {
                    seed = 1664525 * seed + 1013904223;
                    image.ptr(y)[3 * x + c] = (x + y * c + (seed >> 28)) % 256;
                }
            }
        }
        auto bytes = rasto::encode(image, rasto::Encoding::jpeg);
        std::ofstream file(argv[2], std::ios::binary);
        file.write(reinterpret_cast<const char *>(bytes.data()), bytes.size());
        file.close();
        return file ? 0 : 1;
    }
    if (argc == 2) {
        std::ifstream file(argv[1], std::ios::binary);
        rasto::Bytes jpeg(std::istreambuf_iterator<char>{file}, {});
        auto photo = rasto::decode(jpeg);
        std::cout << photo.cols << "x" << photo.rows << '\n';
        measure("JPEG decode", [&] { rasto::decode(jpeg); });
        measure("JPEG encode", [&] { rasto::encode(photo, rasto::Encoding::jpeg); });
        measure("Area resize", [&] { rasto::resize(photo, {576, 0}); });
        measure("Quarter turn", [&] { rasto::turn(photo, 1); });
        measure("Rotate 17 degrees", [&] { rasto::rotate(photo, 17); });
        measure("Sharpen", [&] { rasto::sharpen(photo, rasto::Sharpen::strong); });
        measure("Sierra gamma", [&] { rasto::print(photo, rasto::PrintStyle::sierra_gamma); });
        return 0;
    }
    for (const rasto::Size size : {rasto::Size{576, 1000}, rasto::Size{4000, 3000}}) {
        std::cout << size.width << "x" << size.height << '\n';
        rasto::Image source(size, 1);
        for (int y = 0; y < size.height; ++y)
            for (int x = 0; x < size.width; ++x)
                source.ptr(y)[x] = static_cast<std::uint8_t>(x % 256);
        auto jpeg = rasto::encode(source, rasto::Encoding::jpeg);
        measure("Floyd-Steinberg", [&] { rasto::dither(source, rasto::Diffusion::floyd_steinberg); });
        measure("JJN", [&] { rasto::dither(source, rasto::Diffusion::jarvis_judice_ninke); });
        measure("JPEG to 576-wide packed print", [&] {
            auto target = rasto::resize(rasto::decode(jpeg), {576, 0});
            rasto::pack_mono(rasto::print(target, rasto::PrintStyle::floyd_plus));
        });
    }
}
