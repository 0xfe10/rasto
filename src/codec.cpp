#include "internal.hpp"
#include <array>
#include <cstdio>
#include <type_traits>
#include <csetjmp>
#include <jpeglib.h>
#include <jerror.h>
#include <png.h>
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
    Size size{};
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
// Keep mutable codec state outside the setjmp frame. No C++ objects with
// destructors are created between setjmp and a potentially failing codec call.
struct JpegError {
    jpeg_error_mgr manager;
    std::jmp_buf jump;
    static void fail(j_common_ptr info) { std::longjmp(reinterpret_cast<JpegError *>(info->err)->jump, 1); }
};
// Keep the destination valid even when encoding aborts after a buffer growth.
struct JpegOutput {
    jpeg_destination_mgr manager{};
    Bytes bytes;
    static void start(j_compress_ptr j) {
        auto &out = *reinterpret_cast<JpegOutput *>(j->dest);
        out.manager.next_output_byte = out.bytes.data();
        out.manager.free_in_buffer = out.bytes.size();
    }
    static boolean grow(j_compress_ptr j) {
        auto &out = *reinterpret_cast<JpegOutput *>(j->dest);
        auto used = out.bytes.size();
        out.bytes.resize(used * 2);
        out.manager.next_output_byte = out.bytes.data() + used;
        out.manager.free_in_buffer = used;
        return TRUE;
    }
    static void finish(j_compress_ptr j) {
        auto &out = *reinterpret_cast<JpegOutput *>(j->dest);
        out.bytes.resize(out.bytes.size() - out.manager.free_in_buffer);
    }
};
template <class Codec> struct Jpeg {
    Codec info{};
    JpegError error{};
    Image image;
    JpegOutput output;
    Jpeg() {
        info.err = jpeg_std_error(&error.manager);
        error.manager.error_exit = JpegError::fail;
    }
    ~Jpeg() { jpeg_destroy(reinterpret_cast<j_common_ptr>(&info)); }
    [[noreturn]] void failed() {
        if (error.manager.msg_code == JERR_OUT_OF_MEMORY)
            throw std::bad_alloc();
        if constexpr (std::is_same_v<Codec, jpeg_decompress_struct>)
            throw std::invalid_argument("invalid JPEG data");
        throw std::runtime_error("JPEG encoding failed");
    }
};

Image read_jpeg(const Bytes &bytes) {
    auto state = std::make_unique<Jpeg<jpeg_decompress_struct>>();
    auto &j = state->info;
    if (setjmp(state->error.jump))
        state->failed();
    jpeg_create_decompress(&j);
    jpeg_mem_src(&j, bytes.data(), bytes.size());
    jpeg_read_header(&j, TRUE);
    detail::check_size(j.image_width, j.image_height);
    const bool cmyk = j.num_components == 4;
    j.out_color_space = cmyk ? JCS_CMYK : j.num_components == 1 ? JCS_GRAYSCALE : JCS_EXT_BGR;
    jpeg_start_decompress(&j);
    state->image = Image(j.output_height, j.output_width, j.output_components);
    while (j.output_scanline < j.output_height) {
        auto row = state->image.ptr(j.output_scanline);
        jpeg_read_scanlines(&j, &row, 1);
    }
    jpeg_finish_decompress(&j);
    if (!cmyk)
        return state->image;
    Image color(state->image.size(), 3);
    for (int y = 0; y < color.rows; ++y) {
        auto p = state->image.ptr(y);
        auto dst = color.ptr(y);
        for (int x = 0; x < color.cols; ++x, p += 4)
            for (int c = 2; c >= 0; --c)
                // Preserve the original 8-bit subtractive rounding at ink thresholds.
                *dst++ = p[3] - (((255 - p[c]) * p[3]) >> 8);
    }
    return color;
}

Bytes write_jpeg(const Image &image, int quality) {
    auto state = std::make_unique<Jpeg<jpeg_compress_struct>>();
    auto &j = state->info;
    if (setjmp(state->error.jump))
        state->failed();
    jpeg_create_compress(&j);
    state->output.bytes.resize(4096);
    j.dest = &state->output.manager;
    j.dest->init_destination = JpegOutput::start;
    j.dest->empty_output_buffer = JpegOutput::grow;
    j.dest->term_destination = JpegOutput::finish;
    j.image_width = image.cols;
    j.image_height = image.rows;
    j.input_components = image.channels();
    j.in_color_space = image.channels() == 1 ? JCS_GRAYSCALE : JCS_EXT_BGR;
    jpeg_set_defaults(&j);
    jpeg_set_quality(&j, quality, TRUE);
    jpeg_start_compress(&j, TRUE);
    while (j.next_scanline < j.image_height) {
        auto row = const_cast<uchar *>(image.ptr(j.next_scanline));
        jpeg_write_scanlines(&j, &row, 1);
    }
    jpeg_finish_compress(&j);
    return std::move(state->output.bytes);
}

struct Png : png_image {
    Png() : png_image{} { version = PNG_IMAGE_VERSION; }
    ~Png() { png_image_free(this); }
};
// The simplified PNG reader applies display gamma. Use explicit transforms
// instead so color metadata does not change the stored sample values.
struct PngReader {
    png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
    png_infop info = png ? png_create_info_struct(png) : nullptr;
    const uchar *next;
    std::size_t remaining;
    Image image;
    ~PngReader() {
        if (png)
            png_destroy_read_struct(&png, &info, nullptr);
    }
    static void read(png_structp png, png_bytep dst, png_size_t n) {
        auto &src = *static_cast<PngReader *>(png_get_io_ptr(png));
        if (n > src.remaining)
            png_error(png, "truncated PNG");
        std::memcpy(dst, src.next, n);
        src.next += n;
        src.remaining -= n;
    }
};
Image read_png(const Bytes &bytes) {
    auto state = std::make_unique<PngReader>();
    auto png = state->png;
    auto info = state->info;
    if (!info)
        throw std::bad_alloc();
    if (setjmp(png_jmpbuf(png)))
        throw std::invalid_argument("invalid PNG data");
    state->next = bytes.data();
    state->remaining = bytes.size();
    png_set_read_fn(png, state.get(), PngReader::read);
    png_read_info(png, info);
    const int type = png_get_color_type(png, info);
    if (type == PNG_COLOR_TYPE_PALETTE)
        png_set_palette_to_rgb(png);
    if (type == PNG_COLOR_TYPE_GRAY && png_get_bit_depth(png, info) < 8)
        png_set_expand_gray_1_2_4_to_8(png);
    if (type == PNG_COLOR_TYPE_GRAY_ALPHA)
        png_set_gray_to_rgb(png);
    if (type & PNG_COLOR_MASK_COLOR) {
        if (png_get_valid(png, info, PNG_INFO_tRNS))
            png_set_tRNS_to_alpha(png);
        png_set_bgr(png);
    }
    int passes = png_set_interlace_handling(png);
    png_read_update_info(png, info);
    state->image =
        Image(png_get_image_height(png, info), png_get_image_width(png, info), png_get_channels(png, info));
    if (png_get_rowbytes(png, info) != state->image.stride)
        throw std::invalid_argument("unexpected PNG row size");
    for (int pass = 0; pass < passes; ++pass)
        for (int y = 0; y < state->image.rows; ++y)
            png_read_row(png, state->image.ptr(y), nullptr);
    png_read_end(png, nullptr);
    return state->image;
}
Bytes write_png(const Image &image) {
    Png png;
    png.width = image.cols;
    png.height = image.rows;
    png.format = image.channels() == 4   ? PNG_FORMAT_BGRA
                 : image.channels() == 3 ? PNG_FORMAT_BGR
                                         : PNG_FORMAT_GRAY;
    png.flags = PNG_IMAGE_FLAG_FAST;
    Bytes bytes(PNG_IMAGE_PNG_SIZE_MAX(png));
    png_alloc_size_t length = bytes.size();
    if (!png_image_write_to_memory(&png, bytes.data(), &length, 0, image.data, image.stride, nullptr))
        throw std::runtime_error("PNG encoding failed");
    bytes.resize(length);
    return bytes;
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
    auto image = bytes[0] == 137 ? read_png(bytes) : read_jpeg(bytes);
    detail::check(image);
    if (image.size() != header.size)
        throw std::invalid_argument("decoded dimensions disagree with header");
    return apply_orientation ? orient(image, header.orientation) : image;
}
Bytes encode(const Image &image, Encoding format, int quality) {
    detail::check(image);
    switch (format) {
    case Encoding::jpeg:
        if (quality < 0 || quality > 100)
            throw std::invalid_argument("JPEG quality outside [0,100]");
        return write_jpeg(flatten(image), quality);
    case Encoding::png:
        return write_png(detail::resampling_input(image));
    default:
        throw std::invalid_argument("unknown encoding");
    }
}
} // namespace rasto
