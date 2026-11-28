#include <rasto/rasto.h>
#include "internal.hpp"
#include <cstdio>
#include <cstring>
#include <limits>
#include <new>

struct rasto_image_v1 {
    rasto::Image image;
};
struct rasto_bytes_v1 {
    rasto::Bytes bytes;
};

namespace {
thread_local char message[256];
void require(bool condition, const char *why) {
    if (!condition)
        throw std::invalid_argument(why);
}
template <class F> rasto_status_v1 guarded(F action) noexcept {
    message[0] = 0;
    try {
        action();
        return RASTO_OK;
    } catch (const std::bad_alloc &) {
        std::snprintf(message, sizeof(message), "allocation failed");
        return RASTO_NO_MEMORY;
    } catch (const std::invalid_argument &e) {
        std::snprintf(message, sizeof(message), "%s", e.what());
        return RASTO_INVALID;
    } catch (const cv::Exception &e) {
        std::snprintf(message, sizeof(message), "%s", e.what());
        return e.code == cv::Error::StsNoMem ? RASTO_NO_MEMORY : RASTO_FAILURE;
    } catch (const std::exception &e) {
        std::snprintf(message, sizeof(message), "%s", e.what());
        return RASTO_FAILURE;
    } catch (...) {
        std::snprintf(message, sizeof(message), "native processing failed");
        return RASTO_FAILURE;
    }
}
template <class T, class F> rasto_status_v1 produce(T **out, F action) noexcept {
    return guarded([&] {
        require(out, "missing output handle");
        *out = nullptr;
        *out = new T{action()};
    });
}
const rasto::Image &value(const rasto_image_v1 *input) {
    require(input, "missing image handle");
    return input->image;
}
rasto::Image apply(const rasto::Image &image, const rasto_op_v1 &op) {
    using namespace rasto;
    switch (op.code) {
    case RASTO_MIRROR:
        return mirror(image, static_cast<Axis>(op.a));
    case RASTO_ROTATE:
        return rotate(image, op.degrees);
    case RASTO_TURN:
        return turn(image, op.a);
    case RASTO_CROP:
        return crop(image, {op.a, op.b, op.c, op.d});
    case RASTO_RESIZE:
        return resize(image, {op.a, op.b});
    case RASTO_ORIENT:
        return orient(image, static_cast<Orientation>(op.a));
    case RASTO_FLATTEN:
        require(op.a >= 0 && op.a <= 255 && op.b >= 0 && op.b <= 255 && op.c >= 0 && op.c <= 255,
                "invalid matte color");
        return flatten(
            image, {static_cast<uint8_t>(op.c), static_cast<uint8_t>(op.b), static_cast<uint8_t>(op.a)});
    case RASTO_TRANSFORM:
        require((op.d & ~3) == 0, "invalid transform flags");
        return transform(image, {{op.a, op.b}, op.c, (op.d & 1) != 0, (op.d & 2) != 0});
    case RASTO_SHARPEN:
        return sharpen(image, static_cast<Sharpen>(op.a));
    case RASTO_CONTRAST:
        return local_contrast(image, static_cast<Contrast>(op.a));
    case RASTO_SCAN_BINARY:
        return scan_binary(image);
    case RASTO_ENHANCE_GRAY:
        return enhance_gray(image);
    case RASTO_SCAN_ENHANCE:
        return scan_enhance(image);
    case RASTO_DITHER:
        return dither(image, static_cast<Diffusion>(op.a));
    case RASTO_PRINT:
        return print(image, static_cast<PrintStyle>(op.a));
    case RASTO_GRAYSCALE:
        return grayscale(image);
    default:
        throw std::invalid_argument("unknown operation");
    }
}
} // namespace
extern "C" {
uint32_t RASTO_CALL rasto_v1_abi_version(void) { return 1; }
const char *RASTO_CALL rasto_v1_last_error(void) { return message; }
rasto_status_v1 RASTO_CALL rasto_v1_decode(const uint8_t *data, size_t size, int32_t orient, rasto_image_v1 **out) {
    return produce(out, [&] {
        require(data && size && size <= static_cast<size_t>(std::numeric_limits<int>::max()),
                "invalid encoded input");
        require(orient == 0 || orient == 1, "invalid orientation flag");
        return rasto::decode({data, data + size}, orient != 0);
    });
}
rasto_status_v1 RASTO_CALL rasto_v1_from_pixels(const uint8_t *data, size_t size, int32_t width, int32_t height,
                                     int32_t channels, size_t stride, rasto_image_v1 **out) {
    return produce(out, [&] {
        rasto::detail::check_size(width, height);
        require(data && (channels == 1 || channels == 3 || channels == 4), "invalid pixel input");
        const size_t row = static_cast<size_t>(width) * channels;
        require(stride >= row && size >= row && static_cast<size_t>(height - 1) <= (size - row) / stride,
                "invalid pixel buffer size");
        rasto::Image image(height, width, CV_8UC(channels));
        for (int y = 0; y < height; ++y)
            std::memcpy(image.ptr(y), data + static_cast<size_t>(y) * stride, row);
        return image;
    });
}
rasto_status_v1 RASTO_CALL rasto_v1_apply(const rasto_image_v1 *image, const rasto_op_v1 *ops, size_t count,
                               rasto_image_v1 **out) {
    return produce(out, [&] {
        require(!count || ops, "missing operation array");
        auto result = value(image);
        for (size_t i = 0; i < count; ++i)
            result = apply(result, ops[i]);
        return result;
    });
}
rasto_status_v1 RASTO_CALL rasto_v1_encode(const rasto_image_v1 *image, int32_t encoding, int32_t quality,
                                rasto_bytes_v1 **out) {
    return produce(out, [&] {
        require(encoding == RASTO_PNG || encoding == RASTO_JPEG, "unknown encoding");
        return rasto::encode(
            value(image), encoding == RASTO_PNG ? rasto::Encoding::png : rasto::Encoding::jpeg, quality);
    });
}
rasto_status_v1 RASTO_CALL rasto_v1_pack(const rasto_image_v1 *image, rasto_bytes_v1 **out) {
    return produce(out, [&] { return rasto::pack_mono(value(image)); });
}
rasto_status_v1 RASTO_CALL rasto_v1_pixels(const rasto_image_v1 *image, const uint8_t **data, int32_t *width,
                                int32_t *height, int32_t *channels, size_t *stride) {
    return guarded([&] {
        require(data && width && height && channels && stride, "missing view output");
        *data = nullptr;
        *width = *height = *channels = 0;
        *stride = 0;
        const auto &src = value(image);
        *data = src.data;
        *width = src.cols;
        *height = src.rows;
        *channels = src.channels();
        *stride = src.step[0];
    });
}
const uint8_t *RASTO_CALL rasto_v1_bytes_data(const rasto_bytes_v1 *bytes) {
    return bytes ? bytes->bytes.data() : nullptr;
}
size_t RASTO_CALL rasto_v1_bytes_size(const rasto_bytes_v1 *bytes) { return bytes ? bytes->bytes.size() : 0; }
void RASTO_CALL rasto_v1_bytes_free(rasto_bytes_v1 *bytes) { delete bytes; }
void RASTO_CALL rasto_v1_image_free(rasto_image_v1 *image) { delete image; }
}
