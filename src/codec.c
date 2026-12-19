#include "internal.h"
#include <stdio.h>
#include <jpeglib.h>
#include <jerror.h>
#include <png.h>
static uint16_t be16(const uchar *p) { return (uint16_t)((p[0] << 8) | p[1]); }
static uint32_t be32(const uchar *p) { return ((uint32_t)(be16(p)) << 16) | be16(p + 2); }

// Only read the orientation entry in TIFF IFD0. Malformed optional metadata
// does not prevent decoding an otherwise valid raster.
static unsigned u16(bool le, const uchar *q) { return le ? (unsigned)(q[0] | (q[1] << 8)) : be16(q); }
static int exif(const uchar *p, size_t length) {
    if (length < 8)
        return 1;
    const bool le = p[0] == 'I' && p[1] == 'I';
    if (!le && !(p[0] == 'M' && p[1] == 'M'))
        return 1;
    if (u16(le, p + 2) != 42)
        return 1;
    uint32_t offset = le ? u16(le, p + 4) | (u16(le, p + 6) << 16) : be32(p + 4);
    if (offset > length - 2)
        return 1;
    const uint32_t count = u16(le, p + offset);
    const uchar *entries = p + offset + 2;
    if (count > (length - offset - 2) / 12)
        return 1;
    for (unsigned i = 0; i < count; ++i) {
        const uchar *entry = entries + i * 12;
        if (u16(le, entry) != 0x112 || u16(le, entry + 2) != 3)
            continue;
        if (u16(le, entry + 4) != (le ? 1u : 0u) || u16(le, entry + 6) != (le ? 0u : 1u))
            continue;
        unsigned value = u16(le, entry + 8);
        if (value >= 1 && value <= 8)
            return (int)(value);
    }
    return 1;
}

typedef struct {
    Size size;
    int orientation;
} Header;

static Header png_header(Context *ctx, const uchar *data, size_t size) {
    if (size < 33 || be32(data + 8) != 13 || memcmp(data + 12, "IHDR", 4))
        invalid("invalid PNG header");
    uint32_t w = be32(data + 16), h = be32(data + 20);
    rasto_check_size(ctx, w, h);
    if (data[24] > 8)
        invalid("high bit-depth PNG is unsupported");
    Header header = {{(int)w, (int)h}, 1};
    for (size_t pos = 8; size - pos >= 12;) {
        const uint32_t length = be32(data + pos);
        if (length > size - pos - 12)
            invalid("truncated PNG chunk");
        if (!memcmp(data + pos + 4, "eXIf", 4))
            header.orientation = exif(data + pos + 8, length);
        if (!memcmp(data + pos + 4, "IEND", 4))
            break;
        pos += (size_t)(length) + 12;
    }
    return header;
}

static Header jpeg_header(Context *ctx, const uchar *data, size_t size) {
    Header header = {{0, 0}, 1};
    for (size_t pos = 2; pos < size;) {
        if (data[pos++] != 0xff)
            invalid("invalid JPEG marker");
        while (pos < size && data[pos] == 0xff)
            ++pos;
        if (pos == size)
            break;
        const uchar marker = data[pos++];
        if (marker == 0xda || marker == 0xd9)
            break;
        if (marker == 0x01 || (marker >= 0xd0 && marker <= 0xd7))
            continue;
        if (size - pos < 2)
            break;
        const uint32_t length = be16(data + pos);
        if (length < 2 || length > size - pos)
            invalid("truncated JPEG segment");
        const uchar *payload = data + pos + 2;
        if (marker == 0xe1 && length >= 8 && !memcmp(payload, "Exif\0\0", 6))
            header.orientation = exif(payload + 6, length - 8);
        if (marker >= 0xc0 && marker <= 0xcf && marker != 0xc4 && marker != 0xc8 && marker != 0xcc) {
            if (length < 8 || header.size.width || payload[0] != 8)
                invalid("unsupported JPEG frame");
            header.size = (Size){be16(payload + 3), be16(payload + 1)};
            rasto_check_size(ctx, header.size.width, header.size.height);
        }
        pos += length;
    }
    if (!header.size.width)
        invalid("missing JPEG frame");
    return header;
}

typedef struct {
    struct jpeg_error_mgr manager;
    Context *ctx;
} JpegError;

static void jpeg_failure(j_common_ptr info) {
    Context *ctx = ((JpegError *)info->err)->ctx;
    if (info->err->msg_code == JERR_OUT_OF_MEMORY)
        oom();
    if (info->is_decompressor)
        invalid("invalid JPEG data");
    rasto_fail(ctx, RASTO_FAILURE, "JPEG encoding failed");
}
static void destroy_jpeg(void *p) { jpeg_destroy(p); }
static void setup_jpeg(Context *ctx, j_common_ptr info) {
    JpegError *error = rasto_allocate(ctx, 1, sizeof *error);
    error->ctx = ctx;
    info->err = jpeg_std_error(&error->manager);
    error->manager.error_exit = jpeg_failure;
    ctx->codec = info;
    ctx->destroy = destroy_jpeg;
}

static Image read_jpeg(Context *ctx, const uchar *data, size_t size) {
    j_decompress_ptr j = rasto_allocate(ctx, 1, sizeof *j);
    setup_jpeg(ctx, (j_common_ptr)j);
    jpeg_create_decompress(j);
    jpeg_mem_src(j, data, size);
    jpeg_read_header(j, TRUE);
    rasto_check_size(ctx, j->image_width, j->image_height);
    bool cmyk = j->num_components == 4;
    j->out_color_space = cmyk ? JCS_CMYK : j->num_components == 1 ? JCS_GRAYSCALE : JCS_EXT_BGR;
    jpeg_start_decompress(j);
    Image image = rasto_create(ctx, (Size){j->output_width, j->output_height}, j->output_components);
    while (j->output_scanline < j->output_height) {
        uchar *row = row_at(image, j->output_scanline);
        jpeg_read_scanlines(j, &row, 1);
    }
    jpeg_finish_decompress(j);
    if (!cmyk)
        return image;
    Image color = rasto_create(ctx, dimensions(image), 3);
    for (int y = 0; y < color.rows; ++y) {
        uchar *p = row_at(image, y), *dst = row_at(color, y);
        for (int x = 0; x < color.cols; ++x, p += 4)
            for (int c = 2; c >= 0; --c)
                *dst++ = p[3] - (((255 - p[c]) * p[3]) >> 8);
    }
    return color;
}

// Keep the active destination tracked even if libjpeg aborts after growth.
typedef struct {
    struct jpeg_destination_mgr manager;
    Bytes bytes;
} Destination;
static void start_output(j_compress_ptr j) {
    Destination *out = (Destination *)j->dest;
    j->dest->next_output_byte = out->bytes.data;
    j->dest->free_in_buffer = out->bytes.size;
}
static boolean grow_output(j_compress_ptr j) {
    Context *ctx = ((JpegError *)j->err)->ctx;
    Destination *out = (Destination *)j->dest;
    size_t used = out->bytes.size;
    if (used > SIZE_MAX / 2)
        oom();
    uchar *data = rasto_allocate(ctx, 2, used);
    memcpy(data, out->bytes.data, used);
    rasto_detach(ctx, out->bytes.data);
    free(out->bytes.data);
    out->bytes = (Bytes){data, used * 2};
    j->dest->next_output_byte = data + used;
    j->dest->free_in_buffer = used;
    return TRUE;
}
static void finish_output(j_compress_ptr j) {
    Destination *out = (Destination *)j->dest;
    out->bytes.size -= j->dest->free_in_buffer;
}

static Bytes write_jpeg(Context *ctx, Image image, int quality) {
    j_compress_ptr j = rasto_allocate(ctx, 1, sizeof *j);
    setup_jpeg(ctx, (j_common_ptr)j);
    jpeg_create_compress(j);
    Destination *out = rasto_allocate(ctx, 1, sizeof *out);
    out->bytes = (Bytes){rasto_allocate(ctx, 4096, 1), 4096};
    j->dest = &out->manager;
    j->dest->init_destination = start_output;
    j->dest->empty_output_buffer = grow_output;
    j->dest->term_destination = finish_output;
    j->image_width = image.cols;
    j->image_height = image.rows;
    j->input_components = image.channels;
    j->in_color_space = image.channels == 1 ? JCS_GRAYSCALE : JCS_EXT_BGR;
    jpeg_set_defaults(j);
    jpeg_set_quality(j, quality, TRUE);
    jpeg_start_compress(j, TRUE);
    while (j->next_scanline < j->image_height) {
        uchar *row = row_at(image, j->next_scanline);
        jpeg_write_scanlines(j, &row, 1);
    }
    jpeg_finish_compress(j);
    return out->bytes;
}

typedef struct {
    png_structp png;
    png_infop info;
    const uchar *next;
    size_t remaining;
} Reader;
static void destroy_png(void *state) {
    Reader *r = state;
    png_destroy_read_struct(&r->png, &r->info, NULL);
}
static void read_chunk(png_structp png, png_bytep dst, png_size_t n) {
    Reader *r = png_get_io_ptr(png);
    if (n > r->remaining)
        png_error(png, "truncated PNG");
    memcpy(dst, r->next, n);
    r->next += n;
    r->remaining -= n;
}

// Explicit transforms keep color metadata from changing stored sample values.
static Image read_png(Context *ctx, const uchar *data, size_t size) {
    Reader *r = rasto_allocate(ctx, 1, sizeof *r);
    png_structp png = r->png = png_create_read_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
    if (!png)
        oom();
    ctx->destroy = destroy_png;
    ctx->codec = r;
    if (setjmp(png_jmpbuf(png)))
        invalid("invalid PNG data");
    png_infop info = r->info = png_create_info_struct(png);
    if (!info)
        oom();
    r->next = data;
    r->remaining = size;
    png_set_read_fn(png, r, read_chunk);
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
    Size dimensions = {png_get_image_width(png, info), png_get_image_height(png, info)};
    Image image = rasto_create(ctx, dimensions, png_get_channels(png, info));
    if (png_get_rowbytes(png, info) != image.stride)
        invalid("unexpected PNG row size");
    for (int pass = 0; pass < passes; ++pass)
        for (int y = 0; y < image.rows; ++y)
            png_read_row(png, row_at(image, y), NULL);
    png_read_end(png, NULL);
    return image;
}
static Bytes write_png(Context *ctx, Image image) {
    png_image png = {0};
    png.version = PNG_IMAGE_VERSION;
    png.width = image.cols;
    png.height = image.rows;
    png.format = image.channels == 4   ? PNG_FORMAT_BGRA
                 : image.channels == 3 ? PNG_FORMAT_BGR
                                       : PNG_FORMAT_GRAY;
    png.flags = PNG_IMAGE_FLAG_FAST;
    png_alloc_size_t length = PNG_IMAGE_PNG_SIZE_MAX(png);
    uchar *data = rasto_allocate(ctx, length, 1);
    int ok = png_image_write_to_memory(&png, data, &length, 0, image.data, image.stride, NULL);
    png_image_free(&png);
    if (!ok)
        rasto_fail(ctx, RASTO_FAILURE, "PNG encoding failed");
    return (Bytes){data, length};
}
Image rasto_decode(Context *ctx, const uchar *data, size_t size, bool auto_orient) {
    Header header;
    Image image;
    if (size >= 8 && !png_sig_cmp(data, 0, 8)) {
        header = png_header(ctx, data, size);
        image = read_png(ctx, data, size);
    } else if (size >= 2 && data[0] == 0xff && data[1] == 0xd8) {
        header = jpeg_header(ctx, data, size);
        image = read_jpeg(ctx, data, size);
    } else {
        invalid("expected PNG or JPEG");
        return (Image){0};
    }
    if (image.cols != header.size.width || image.rows != header.size.height)
        invalid("decoded dimensions disagree with header");
    return auto_orient ? rasto_orient(ctx, image, header.orientation) : image;
}
Bytes rasto_encode(Context *ctx, Image image, int format, int quality) {
    if (format == RASTO_PNG)
        return write_png(ctx, image);
    if (format != RASTO_JPEG)
        invalid("unknown encoding");
    if (quality < 0 || quality > 100)
        invalid("JPEG quality outside [0,100]");
    return write_jpeg(ctx, white(ctx, image), quality);
}
