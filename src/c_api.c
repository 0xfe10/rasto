#include "internal.h"

// C99 has no standard thread-local specifier. Both supported compiler families
// provide one. Diagnostics are immutable literals, never caller-owned buffers.
#ifdef _MSC_VER
#define TLS __declspec(thread)
#else
#define TLS __thread
#endif
static TLS const char *message = "";

void rasto_fail(Context *ctx, int status, const char *reason) {
    message = reason;
    ctx->status = status;
    longjmp(ctx->jump, 1);
}

static Image apply(Context *ctx, Image image, rasto_op_v1 op) {
    switch (op.code) {
    case RASTO_MIRROR:
        return rasto_mirror(ctx, image, op.a);
    case RASTO_ROTATE:
        return rasto_rotate(ctx, image, op.degrees);
    case RASTO_TURN:
        return rasto_turn(ctx, image, op.a);
    case RASTO_CROP:
        return rasto_crop(ctx, image, (Rect){op.a, op.b, op.c, op.d});
    case RASTO_RESIZE:
        return rasto_resize(ctx, image, (Size){op.a, op.b});
    case RASTO_ORIENT:
        return rasto_orient(ctx, image, op.a);
    case RASTO_FLATTEN:
        if ((unsigned)op.a > 255 || (unsigned)op.b > 255 || (unsigned)op.c > 255)
            invalid("invalid matte color");
        return rasto_flatten(ctx, image, (uchar[]){op.c, op.b, op.a});
    case RASTO_TRANSFORM:
        if (op.d & ~3)
            invalid("invalid transform flags");
        return rasto_transform(ctx, image, op);
    case RASTO_SHARPEN:
        return rasto_sharpen(ctx, image, op.a);
    case RASTO_CONTRAST:
        return rasto_local_contrast(ctx, image, op.a);
    case RASTO_SCAN_BINARY:
        return rasto_scan_binary(ctx, image);
    case RASTO_ENHANCE_GRAY:
        return rasto_enhance_gray(ctx, image);
    case RASTO_SCAN_ENHANCE:
        return rasto_scan_enhance(ctx, image);
    case RASTO_DITHER:
        return rasto_dither(ctx, image, op.a);
    case RASTO_PRINT:
        return rasto_print(ctx, image, op.a);
    case RASTO_GRAYSCALE:
        return rasto_grayscale(ctx, image);
    default:
        invalid("unknown operation");
    }
    return image;
}

static int end_call(Context *ctx) {
    if (ctx->destroy)
        ctx->destroy(ctx->codec);
    rasto_discard_except(ctx, NULL);
    int status = ctx->status;
    free(ctx);
    return status;
}
// Clear the output before validation. Only heap state changes across longjmp.
#define BEGIN_CALL(out)                                                                                 \
    message = "";                                                                                       \
    if (!(out)) {                                                                                       \
        message = "missing output handle";                                                              \
        return RASTO_INVALID;                                                                           \
    }                                                                                                   \
    *(out) = NULL;                                                                                      \
    Context *ctx = calloc(1, sizeof *ctx);                                                              \
    if (!ctx) {                                                                                         \
        message = "allocation failed";                                                                  \
        return RASTO_NO_MEMORY;                                                                         \
    }                                                                                                   \
    if (setjmp(ctx->jump))                                                                              \
    return end_call(ctx)

static int return_image(Context *ctx, Image image, Image **out) {
    Image *handle = malloc(sizeof *handle);
    if (!handle)
        oom();
    *handle = image;
    rasto_detach(ctx, image.base);
    *out = handle;
    return end_call(ctx);
}
static int return_bytes(Context *ctx, Bytes bytes, Bytes **out) {
    Bytes *handle = malloc(sizeof *handle);
    if (!handle)
        oom();
    *handle = bytes;
    rasto_detach(ctx, bytes.data);
    *out = handle;
    return end_call(ctx);
}
uint32_t RASTO_CALL rasto_v1_abi_version(void) { return 1; }
const char *RASTO_CALL rasto_v1_last_error(void) { return message; }
rasto_status_v1 RASTO_CALL rasto_v1_decode(const uchar *data, size_t size, int32_t auto_orient,
                                           Image **out) {
    BEGIN_CALL(out);
    if (!data || !size || size > INT_MAX)
        invalid("invalid encoded input");
    if (auto_orient != 0 && auto_orient != 1)
        invalid("invalid orientation flag");
    return return_image(ctx, rasto_decode(ctx, data, size, auto_orient), out);
}
rasto_status_v1 RASTO_CALL rasto_v1_from_pixels(const uchar *data, size_t size, int32_t width,
                                                int32_t height, int32_t channels, size_t stride,
                                                Image **out) {
    BEGIN_CALL(out);
    rasto_check_size(ctx, width, height);
    if (!data || (channels != 1 && channels != 3 && channels != 4))
        invalid("invalid pixel input");
    size_t row = (size_t)width * channels;
    if (stride < row || size < row || (size_t)(height - 1) > (size - row) / stride)
        invalid("invalid pixel buffer size");
    Size dimensions = {width, height};
    Image image = rasto_create(ctx, dimensions, channels);
    for (int y = 0; y < height; ++y)
        memcpy(row_at(image, y), data + y * stride, row);
    return return_image(ctx, image, out);
}
rasto_status_v1 RASTO_CALL rasto_v1_apply(const Image *image, const rasto_op_v1 *ops, size_t count,
                                          Image **out) {
    BEGIN_CALL(out);
    if (!image)
        invalid("missing image handle");
    if (count && !ops)
        invalid("missing operation array");
    if (count > SIZE_MAX / sizeof *ops)
        invalid("invalid operation count");
    Image result = *image;
    for (size_t i = 0; i < count; ++i) {
        result = apply(ctx, result, ops[i]);
        rasto_discard_except(ctx, result.base);
    }
    // Identity operations and crops can still point into the borrowed input.
    if (result.base == image->base) {
        Image copy = rasto_create(ctx, dimensions(result), result.channels);
        for (int y = 0; y < result.rows; ++y)
            memcpy(row_at(copy, y), row_at(result, y), copy.stride);
        result = copy;
    }
    return return_image(ctx, result, out);
}
rasto_status_v1 RASTO_CALL rasto_v1_encode(const Image *image, int32_t encoding, int32_t quality,
                                           Bytes **out) {
    BEGIN_CALL(out);
    if (!image)
        invalid("missing image handle");
    return return_bytes(ctx, rasto_encode(ctx, *image, encoding, quality), out);
}
rasto_status_v1 RASTO_CALL rasto_v1_pack(const Image *image, Bytes **out) {
    BEGIN_CALL(out);
    if (!image)
        invalid("missing image handle");
    return return_bytes(ctx, rasto_pack_mono(ctx, *image), out);
}
rasto_status_v1 RASTO_CALL rasto_v1_pixels(const Image *image, const uchar **data, int32_t *width,
                                           int32_t *height, int32_t *channels, size_t *stride) {
    message = "";
    if (!data || !width || !height || !channels || !stride) {
        message = "missing view output";
        return RASTO_INVALID;
    }
    *data = NULL;
    *width = *height = *channels = 0;
    *stride = 0;
    if (!image) {
        message = "missing image handle";
        return RASTO_INVALID;
    }
    *data = image->data;
    *width = image->cols;
    *height = image->rows;
    *channels = image->channels;
    *stride = image->stride;
    return RASTO_OK;
}
const uchar *RASTO_CALL rasto_v1_bytes_data(const Bytes *bytes) { return bytes ? bytes->data : NULL; }
size_t RASTO_CALL rasto_v1_bytes_size(const Bytes *bytes) { return bytes ? bytes->size : 0; }
void RASTO_CALL rasto_v1_bytes_free(Bytes *bytes) {
    if (bytes)
        free(bytes->data);
    free(bytes);
}
void RASTO_CALL rasto_v1_image_free(Image *image) {
    if (image)
        free(image->base);
    free(image);
}
