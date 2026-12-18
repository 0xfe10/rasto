#include "internal.hpp"
#include <cstring>

namespace rasto {
Image::Image(int height, int width, int count, uchar *external, std::size_t pitch)
    : components(count), rows(height), cols(width), data(external) {
    detail::check_size(width, height);
    if (count != 1 && count != 3 && count != 4)
        throw std::invalid_argument("expected gray, BGR or BGRA");
    const auto row = static_cast<std::size_t>(width) * count;
    stride = pitch ? pitch : row;
    if (stride < row || stride > std::numeric_limits<std::size_t>::max() / height)
        throw std::invalid_argument("invalid row stride");
    if (!external) {
        owner.reset(new uchar[stride * rows]);
        data = owner.get();
    }
}

Image Image::clone() const {
    detail::check(*this);
    Image copy(size(), channels());
    for (int y = 0; y < rows; ++y)
        std::memcpy(copy.ptr(y), ptr(y), copy.stride);
    return copy;
}
} // namespace rasto
