#include "internal.hpp"
#include <opencv2/imgcodecs.hpp>
#include <array>
#include <cstring>
#include <limits>

namespace rasto {
namespace {
using Byte = std::uint8_t;

std::uint16_t be16(const Byte *p) { return static_cast<std::uint16_t>((p[0] << 8) | p[1]); }
std::uint32_t be32(const Byte *p) { return (static_cast<std::uint32_t>(be16(p)) << 16) | be16(p + 2); }

// Only read the orientation entry in TIFF IFD0. Malformed optional metadata
// does not prevent decoding an otherwise valid raster.
Orientation exif(const Byte *p, std::size_t length) {
    if (length < 8)
        return Orientation::upright;
    const bool le = p[0] == 'I' && p[1] == 'I';
    if (!le && !(p[0] == 'M' && p[1] == 'M'))
        return Orientation::upright;
    const auto u16 = [le](const Byte *q) -> unsigned { return le ? (q[0] | (q[1] << 8)) : be16(q); };
    if (u16(p + 2) != 42)
        return Orientation::upright;
    std::uint32_t offset = le ? u16(p + 4) | (u16(p + 6) << 16) : be32(p + 4);
    if (offset > length - 2)
        return Orientation::upright;
    const auto count = u16(p + offset);
    const Byte *entries = p + offset + 2;
    if (count > (length - offset - 2) / 12)
        return Orientation::upright;
    for (unsigned i = 0; i < count; ++i) {
        const auto *entry = entries + i * 12;
        if (u16(entry) != 0x112 || u16(entry + 2) != 3)
            continue;
        if (u16(entry + 4) != (le ? 1u : 0u) || u16(entry + 6) != (le ? 0u : 1u))
            continue;
        auto value = u16(entry + 8);
        if (value >= 1 && value <= 8)
            return static_cast<Orientation>(value);
    }
    return Orientation::upright;
}

struct Header {
    cv::Size size{};
    Orientation orientation = Orientation::upright;
};

Header png_header(const Bytes &data) {
    if (data.size() < 33 || be32(data.data() + 8) != 13 || std::memcmp(data.data() + 12, "IHDR", 4))
        throw std::invalid_argument("invalid PNG header");
    auto w = be32(data.data() + 16), h = be32(data.data() + 20);
    detail::check_size(w, h);
    if (data[24] > 8)
        throw std::invalid_argument("high bit-depth PNG is unsupported");
    Header header{{static_cast<int>(w), static_cast<int>(h)}};
    for (std::size_t pos = 8; data.size() - pos >= 12;) {
        const auto length = be32(data.data() + pos);
        if (length > data.size() - pos - 12)
            throw std::invalid_argument("truncated PNG chunk");
        if (!std::memcmp(data.data() + pos + 4, "eXIf", 4))
            header.orientation = exif(data.data() + pos + 8, length);
        if (!std::memcmp(data.data() + pos + 4, "IEND", 4))
            break;
        pos += static_cast<std::size_t>(length) + 12;
    }
    return header;
}

Header jpeg_header(const Bytes &data) {
    Header header;
    for (std::size_t pos = 2; pos < data.size();) {
        if (data[pos++] != 0xff)
            throw std::invalid_argument("invalid JPEG marker");
        while (pos < data.size() && data[pos] == 0xff)
            ++pos;
        if (pos == data.size())
            break;
        const Byte marker = data[pos++];
        if (marker == 0xda || marker == 0xd9)
            break;
        if (marker == 0x01 || (marker >= 0xd0 && marker <= 0xd7))
            continue;
        if (data.size() - pos < 2)
            break;
        const auto length = be16(data.data() + pos);
        if (length < 2 || length > data.size() - pos)
            throw std::invalid_argument("truncated JPEG segment");
        const auto *payload = data.data() + pos + 2;
        if (marker == 0xe1 && length >= 8 && !std::memcmp(payload, "Exif\0\0", 6))
            header.orientation = exif(payload + 6, length - 8);
        if (marker >= 0xc0 && marker <= 0xcf && marker != 0xc4 && marker != 0xc8 && marker != 0xcc) {
            if (length < 8 || !header.size.empty() || payload[0] != 8)
                throw std::invalid_argument("unsupported JPEG frame");
            header.size = {be16(payload + 3), be16(payload + 1)};
            detail::check_size(header.size.width, header.size.height);
        }
        pos += length;
    }
    if (header.size.empty())
        throw std::invalid_argument("missing JPEG frame");
    return header;
}
} // namespace

Image decode(const Bytes &bytes, bool apply_orientation) {
    if (bytes.size() > static_cast<std::size_t>(std::numeric_limits<int>::max()))
        throw std::invalid_argument("encoded input too large");
    constexpr std::array<Byte, 8> png = {137, 80, 78, 71, 13, 10, 26, 10};
    Header header;
    if (bytes.size() >= png.size() && !std::memcmp(bytes.data(), png.data(), png.size()))
        header = png_header(bytes);
    else if (bytes.size() >= 2 && bytes[0] == 0xff && bytes[1] == 0xd8)
        header = jpeg_header(bytes);
    else
        throw std::invalid_argument("expected PNG or JPEG");
    auto image = cv::imdecode(bytes, cv::IMREAD_UNCHANGED);
    detail::check(image);
    if (image.size() != header.size)
        throw std::invalid_argument("decoded dimensions disagree with header");
    return apply_orientation ? orient(image, header.orientation) : image;
}
Bytes encode(const Image &image, Encoding format, int quality) {
    detail::check(image);
    Bytes out;
    bool ok;
    switch (format) {
    case Encoding::jpeg:
        if (quality < 0 || quality > 100)
            throw std::invalid_argument("JPEG quality outside [0,100]");
        ok = cv::imencode(".jpg", flatten(image), out, {cv::IMWRITE_JPEG_QUALITY, quality});
        break;
    case Encoding::png:
        ok = cv::imencode(".png", image, out);
        break;
    default:
        throw std::invalid_argument("unknown encoding");
    }
    if (!ok)
        throw std::runtime_error("image encoding failed");
    return out;
}
} // namespace rasto
