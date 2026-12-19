#include "internal.h"

// Interpolate premultiplied color so invisible RGB does not bleed into edges.
static Image alpha_space(Context *ctx, Image input, bool premultiply) {
    if (input.channels != 4)
        return input;
    Image out = rasto_create(ctx, dimensions(input), input.channels);
    for (int y = 0; y < input.rows; ++y) {
        const uchar *src = row_at(input, y);
        uchar *dst = row_at(out, y);
        for (int x = 0; x < input.cols; ++x) {
            const int a = src[4 * x + 3];
            dst[4 * x + 3] = (uchar)(a);
            for (int c = 0; c < 3; ++c) {
                int value = src[4 * x + c];
                dst[4 * x + c] = saturate(premultiply ? (value * a + 127) / 255
                                                      : (a ? (value * 255 + a / 2) / a : 0));
            }
        }
    }
    return out;
}

// A whole-number reduction is the average of disjoint source rectangles.
// Use wide sums for large rectangles without per-pixel coefficient storage.
static Image reduce_integer(Context *ctx, Image src, Size size) {
    const int nx = src.cols / size.width, ny = src.rows / size.height;
    const int channels = src.channels;
    const int64_t count = (int64_t)(nx)*ny;
    Image out = rasto_create(ctx, size, src.channels);
    for (int y = 0; y < out.rows; ++y) {
        uchar *dest = row_at(out, y);
        for (int x = 0; x < out.cols; ++x) {
            int64_t sums[4] = {0};
            for (int j = 0; j < ny; ++j) {
                const uchar *row = row_at(src, y * ny + j) + x * nx * channels;
                for (int i = 0; i < nx; ++i)
                    for (int c = 0; c < channels; ++c)
                        sums[c] += row[i * channels + c];
            }
            for (int c = 0; c < channels; ++c)
                dest[x * channels + c] = count >= 4096 || (nx == 2 && ny == 2)
                                             ? (sums[c] + count / 2) / count
                                             : lrint(sums[c] * (1.f / count));
        }
    }
    return out;
}

// Accumulate each source row once with precomputed fractional pixel coverage.
typedef struct {
    int src, dst;
    float value;
} Weight;
static Weight *coverage(Context *ctx, int from, int to, int *count) {
    // Each interval boundary splits at most one source pixel.
    Weight *weights = rasto_allocate(ctx, from + to, sizeof *weights);
    *count = 0;
    const double scale = (double)(from) / to;
    for (int i = 0; i < to; ++i) {
        const double left = i * scale, right = (i + 1) * scale;
        for (int x = (int)(left); x < from && x < right; ++x) {
            double overlap = fmin(right, x + 1.0) - fmax(left, (double)(x));
            if (overlap > 1e-3)
                weights[(*count)++] = (Weight){x, i, (float)(overlap / scale)};
        }
    }
    return weights;
}
static Image area(Context *ctx, Image src, Size size) {
    const int N = src.channels;
    int nx, ny;
    Weight *xs = coverage(ctx, src.cols, size.width, &nx),
           *ys = coverage(ctx, src.rows, size.height, &ny);
    Image out = rasto_create(ctx, size, N);
    size_t length = size.width * N;
    float *row = rasto_allocate(ctx, length, sizeof *row),
          *sum = rasto_allocate(ctx, length, sizeof *sum);
    int y = 0, last = -1;
    for (int k = 0; k < ny; ++k) {
        Weight v = ys[k];
        if (v.dst != y) {
            for (int i = 0; i < size.width * N; ++i)
                row_at(out, y)[i] = lrint(sum[i]);
            ++y;
            memset(sum, 0, length * sizeof *sum);
        }
        // A source row straddling a boundary contributes to both adjacent rows.
        if (v.src != last) {
            last = v.src;
            uchar *p = row_at(src, v.src);
            memset(row, 0, length * sizeof *row);
            for (int l = 0; l < nx; ++l)
                for (int c = 0; c < N; ++c)
                    row[xs[l].dst * N + c] += p[xs[l].src * N + c] * xs[l].value;
        }
        for (int i = 0; i < size.width * N; ++i)
            sum[i] += v.value * row[i];
    }
    for (int i = 0; i < size.width * N; ++i)
        row_at(out, y)[i] = lrint(sum[i]);
    return out;
}
typedef struct {
    int a, b, w;
} Linear;
static Linear linear(int i, int from, int to, bool horizontal) {
    float x = (float)((i + 0.5) * from / to - 0.5);
    int a = (int)(floor(x));
    int w = lrint((x - a) * 2048);
    if (horizontal && (a < 0 || a >= from - 1))
        w = 0;
    return (Linear){max(0, a), min(from - 1, a + 1), w};
}
static Image bilinear(Context *ctx, Image src, Size size) {
    const int N = src.channels;
    Image out = rasto_create(ctx, size, N);
    Linear *xs = rasto_allocate(ctx, size.width, sizeof *xs);
    for (int x = 0; x < size.width; ++x)
        xs[x] = linear(x, src.cols, size.width, true);
    for (int y = 0; y < size.height; ++y) {
        Linear v = linear(y, src.rows, size.height, false);
        uchar *p = row_at(src, v.a), *q = row_at(src, v.b);
        uchar *d = row_at(out, y);
        for (int x = 0; x < size.width; ++x) {
            Linear u = xs[x];
            for (int c = 0; c < N; ++c) {
                // Eleven fractional bits per axis, with intermediate truncation.
                int a = (p[u.a * N + c] * (2048 - u.w) + p[u.b * N + c] * u.w) >> 4;
                int b = (q[u.a * N + c] * (2048 - u.w) + q[u.b * N + c] * u.w) >> 4;
                *d++ = (((a * (2048 - v.w)) >> 16) + ((b * v.w) >> 16) + 2) >> 2;
            }
        }
    }
    return out;
}
static inline Image permute(Context *ctx, Image src, bool swap, bool flip_x, bool flip_y, int N) {
    Image out = rasto_create(ctx, swap ? (Size){src.rows, src.cols} : dimensions(src), N);
    // Tile transposes to keep the source and destination rows in cache.
    for (int top = 0; top < out.rows; top += 32)
        for (int left = 0; left < out.cols; left += 32)
            for (int y = top; y < min(top + 32, out.rows); ++y) {
                uchar *d = row_at(out, y) + left * N;
                int v = flip_y ? out.rows - 1 - y : y;
                for (int x = left; x < min(left + 32, out.cols); ++x, d += N) {
                    int u = flip_x ? out.cols - 1 - x : x;
                    memcpy(d, swap ? row_at(src, u) + v * N : row_at(src, v) + u * N, N);
                }
            }
    return out;
}
// Long strips have always used full-precision inverse coordinates.
static Image rotate_wide(Context *ctx, Image src, Size size, double a, double b, double tx, double ty) {
    const uchar border = src.channels == 4 ? 0 : 255;
    const int channels = src.channels;
    Image out = rasto_create(ctx, size, src.channels);
    memset(out.data, border, out.stride * out.rows);
    for (int y = 0; y < size.height; ++y) {
        uchar *dest = row_at(out, y);
        const double bx = b * y + tx, by = a * y + ty;
        for (int x = 0; x < size.width; ++x) {
            const double sx = a * x + bx, sy = -b * x + by;
            if (sx <= -1 || sy <= -1 || sx >= src.cols || sy >= src.rows)
                continue;
            const int x0 = (int)(floor(sx)), y0 = (int)(floor(sy));
            const double dx = sx - x0, dy = sy - y0;
            double sum[4] = {0};
            for (int j = 0; j < 2; ++j) {
                const int py = y0 + j;
                const uchar *row = py >= 0 && py < src.rows ? row_at(src, py) : NULL;
                for (int i = 0; i < 2; ++i) {
                    const int px = x0 + i;
                    const double weight = (j ? dy : 1 - dy) * (i ? dx : 1 - dx);
                    for (int c = 0; c < channels; ++c)
                        sum[c] +=
                            weight * (row && px >= 0 && px < src.cols ? row[px * channels + c] : border);
                }
            }
            for (int c = 0; c < channels; ++c)
                dest[x * channels + c] = lrint(sum[c]);
        }
    }
    return out;
}
static int pixel(Image src, int c, int border, int x, int y) {
    return (unsigned)x < (unsigned)src.cols && (unsigned)y < (unsigned)src.rows
               ? row_at(src, y)[x * src.channels + c]
               : border;
}
static inline Image affine(Context *ctx, Image src, Size size, double a, double b, int N) {
    const double cx = (size.width - 1) * 0.5, cy = (size.height - 1) * 0.5;
    const double tx = (src.cols - 1) * 0.5 - a * cx - b * cy,
                 ty = (src.rows - 1) * 0.5 + b * cx - a * cy;
    if (max(max(src.rows, src.cols), max(size.width, size.height)) >= SHRT_MAX)
        return rotate_wide(ctx, src, size, a, b, tx, ty);
    Image out = rasto_create(ctx, size, N);
    const int border = N == 4 ? 0 : 255;
    // Inverse mapping, rounded to 1/32 pixel after adding 10-bit offsets.
    int *dx = rasto_allocate(ctx, size.width, sizeof *dx),
        *dy = rasto_allocate(ctx, size.width, sizeof *dy);
    for (int x = 0; x < size.width; ++x) {
        dx[x] = lrint(a * x * 1024);
        dy[x] = lrint(-b * x * 1024);
    }
    for (int y = 0; y < size.height; ++y) {
        uchar *d = row_at(out, y);
        int bx = lrint((b * y + tx) * 1024) + 16, by = lrint((a * y + ty) * 1024) + 16;
        for (int x = 0; x < size.width; ++x, d += N) {
            int u = (bx + dx[x]) >> 5, v = (by + dy[x]) >> 5;
            int i = u >> 5, j = v >> 5, fx = u & 31, fy = v & 31;
            if ((unsigned)(i) < (unsigned)(src.cols - 1) && (unsigned)(j) < (unsigned)(src.rows - 1)) {
                uchar *p = row_at(src, j) + i * N, *q = p + src.stride;
                for (int c = 0; c < N; ++c)
                    d[c] = ((p[c] * (32 - fx) + p[c + N] * fx) * (32 - fy) +
                            (q[c] * (32 - fx) + q[c + N] * fx) * fy + 512) >>
                           10;
            } else if (i < -1 || j < -1 || i >= src.cols || j >= src.rows) {
                memset(d, border, N);
            } else {
                for (int c = 0; c < N; ++c) {
                    d[c] = ((pixel(src, c, border, i, j) * (32 - fx) +
                             pixel(src, c, border, i + 1, j) * fx) *
                                (32 - fy) +
                            (pixel(src, c, border, i, j + 1) * (32 - fx) +
                             pixel(src, c, border, i + 1, j + 1) * fx) *
                                fy +
                            512) >>
                           10;
                }
            }
        }
    }
    return out;
}
Image rasto_flatten(Context *ctx, Image image, const uchar *background) {
    if (image.channels != 4)
        return image;
    Image out = rasto_create(ctx, dimensions(image), 3);
    for (int y = 0; y < image.rows; ++y) {
        const uchar *src = row_at(image, y);
        uchar *dst = row_at(out, y);
        for (int x = 0; x < image.cols; ++x) {
            const int a = src[4 * x + 3];
            for (int c = 0; c < 3; ++c) {
                dst[3 * x + c] = (uchar)((a * src[4 * x + c] + (255 - a) * background[c] + 127) / 255);
            }
        }
    }
    return out;
}
Image rasto_orient(Context *ctx, Image image, int orientation) {
    const int index = (int)(orientation);
    if (index < 1 || index > 8)
        invalid("unknown EXIF orientation");
    if (index == 1)
        return image;
    bool swap = index >= 5, flip_x = index == 2 || index == 3 || index == 6 || index == 7,
         flip_y = index == 3 || index == 4 || index == 7 || index == 8;
    if (image.channels == 1)
        return permute(ctx, image, swap, flip_x, flip_y, 1);
    if (image.channels == 3)
        return permute(ctx, image, swap, flip_x, flip_y, 3);
    return permute(ctx, image, swap, flip_x, flip_y, 4);
}
Image rasto_mirror(Context *ctx, Image image, int axis) {
    if (axis != 0 && axis != 1)
        invalid("unknown mirror axis");
    return rasto_orient(ctx, image, axis == 0 ? 2 : 4);
}
Image rasto_turn(Context *ctx, Image image, int quarters) {
    static const int directions[] = {1, 6, 3, 8};
    return rasto_orient(ctx, image, directions[(quarters % 4 + 4) % 4]);
}
Image rasto_rotate(Context *ctx, Image image, double degrees) {
    if (!isfinite(degrees))
        invalid("angle must be finite");
    degrees = remainder(degrees, 360.0);
    if (fmod(degrees, 90.0) == 0)
        return rasto_turn(ctx, image, (int)(degrees / 90));
    const double radians = degrees * (acos(-1.0) / 180);
    const double a = cos(radians), b = sin(radians);
    Size size = {(int)(ceil(image.cols * fabs(a) + image.rows * fabs(b))),
                 (int)(ceil(image.cols * fabs(b) + image.rows * fabs(a)))};
    rasto_check_size(ctx, size.width, size.height);
    Image src = alpha_space(ctx, image, true);
    Image out;
    if (src.channels == 1)
        out = affine(ctx, src, size, a, b, 1);
    else if (src.channels == 3)
        out = affine(ctx, src, size, a, b, 3);
    else
        out = affine(ctx, src, size, a, b, 4);
    return alpha_space(ctx, out, false);
}
Image rasto_crop(Context *ctx, Image image, Rect region) {
    if (region.width <= 0 || region.height <= 0 || region.x < 0 || region.y < 0 ||
        region.x > image.cols - region.width || region.y > image.rows - region.height)
        invalid("crop must lie inside image");
    Image view = image;
    view.data += region.y * image.stride + region.x * image.channels;
    view.cols = region.width;
    view.rows = region.height;
    return view;
}
Image rasto_resize(Context *ctx, Image image, Size target) {
    if (target.width < 0 || target.height < 0)
        invalid("negative target size");
    if (!target.width && !target.height)
        return image;
    int64_t w = target.width, h = target.height;
    if (!w)
        w = (h * image.cols + image.rows / 2) / image.rows;
    if (!h)
        h = (w * image.rows + image.cols / 2) / image.cols;
    if (!w)
        w = 1;
    if (!h)
        h = 1;
    rasto_check_size(ctx, w, h);
    target = (Size){(int)(w), (int)(h)};
    if (w == image.cols && h == image.rows)
        return image;
    Image out;
    Image src = alpha_space(ctx, image, true);
    const bool exact = src.cols % w == 0 && src.rows % h == 0;
    if (exact)
        out = reduce_integer(ctx, src, target);
    else
        out = w <= src.cols && h <= src.rows ? area(ctx, src, target) : bilinear(ctx, src, target);
    return alpha_space(ctx, out, false);
}
Image rasto_transform(Context *ctx, Image image, rasto_op_v1 op) {
    Image out = rasto_turn(ctx, rasto_resize(ctx, image, (Size){op.a, op.b}), op.c);
    if ((op.d & 1) && (op.d & 2))
        return rasto_turn(ctx, out, 2);
    if ((op.d & 1))
        return rasto_mirror(ctx, out, 0);
    if ((op.d & 2))
        return rasto_mirror(ctx, out, 1);
    return out;
}
