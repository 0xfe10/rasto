#include "internal.h"

typedef struct {
    int dx, dy, weight;
} Tap;
static const Tap sierra[] = {{-2, 1, 2}, {-1, 1, 4}, {0, 1, 5}, {1, 1, 4},
                             {2, 1, 2},  {-1, 2, 2}, {0, 2, 3}, {1, 2, 2}};
typedef struct {
    uchar values[256];
} Curve;
static inline Image diffuse(Context *ctx, Image gray, const Tap *taps, int count, int divisor,
                            int rows_count, int right, int right2, const Curve *curve) {
    Image out = rasto_create(ctx, dimensions(gray), 1);
    // Three guard columns on each side absorb weights falling off a row.
    // Only forward rows are retained. Error is accumulated in divisor units.
    const int stride = gray.cols + 6;
    int *errors = rasto_allocate(ctx, stride * rows_count, sizeof *errors);
    for (int y = 0; y < gray.rows; ++y) {
        int *rows[4] = {0};
        for (int r = 0; r < rows_count; ++r)
            rows[r] = errors + ((y + r) % rows_count) * stride + 3;
        uchar *dst = row_at(out, y);
        const uchar *src = row_at(gray, y);
        // Same-row taps only reach the next two pixels.
        int next = 0, pending = 0;
        for (int x = 0; x < gray.cols; ++x) {
            const int pixel = curve ? curve->values[src[x]] : src[x];
            const int value = clamp(pixel + (rows[0][x] + next) / divisor, 0, 255);
            dst[x] = value >= 128 ? 255 : 0;
            const int error = value - dst[x];
            next = pending + right * error;
            pending = right2 * error;
            for (int i = 0; i < count; ++i) {
                Tap tap = taps[i];
                rows[tap.dy][x + tap.dx] += error * tap.weight;
            }
        }
        memset(rows[0] - 3, 0, stride * sizeof *errors);
    }
    return out;
}

static Curve tone_curve(double gamma, double contrast) {
    Curve table;
    for (int i = 0; i < 256; ++i) {
        const double v = fmin(1.0, fmax(0.0, (i / 255.0 - 0.5) * contrast + 0.5));
        table.values[i] = lrint(255 * pow(v, gamma));
    }
    return table;
}
static Image tone(Context *ctx, Image gray, double gamma, double contrast) {
    Curve table = tone_curve(gamma, contrast);
    Image out = rasto_create(ctx, dimensions(gray), 1);
    for (int y = 0; y < gray.rows; ++y)
        for (int x = 0; x < gray.cols; ++x)
            row_at(out, y)[x] = table.values[row_at(gray, y)[x]];
    return out;
}

Image rasto_dither(Context *ctx, Image image, int method) {
    Image gray = rasto_grayscale(ctx, image);
    static const Tap floyd[] = {{-1, 1, 3}, {0, 1, 5}, {1, 1, 1}};
    static const Tap jjn[] = {{-2, 1, 3}, {-1, 1, 5}, {0, 1, 7}, {1, 1, 5}, {2, 1, 3},
                              {-2, 2, 1}, {-1, 2, 3}, {0, 2, 5}, {1, 2, 3}, {2, 2, 1}};
    static const Tap stevenson[] = {{-3, 1, 12}, {-1, 1, 26}, {1, 1, 30}, {3, 1, 16},
                                    {-2, 2, 12}, {0, 2, 26},  {2, 2, 12}, {-3, 3, 5},
                                    {-1, 3, 12}, {1, 3, 12},  {3, 3, 5}};
    switch (method) {
    case 0:
        return diffuse(ctx, gray, floyd, sizeof floyd / sizeof *floyd, 16, 2, 7, 0, NULL);
    case 1:
        return diffuse(ctx, gray, jjn, sizeof jjn / sizeof *jjn, 48, 3, 7, 5, NULL);
    case 2:
        return diffuse(ctx, gray, sierra, sizeof sierra / sizeof *sierra, 32, 3, 5, 3, NULL);
    case 3:
        return diffuse(ctx, gray, stevenson, sizeof stevenson / sizeof *stevenson, 200, 4, 0, 32, NULL);
    }
    invalid("unknown diffusion mode");
    return image;
}

Image rasto_print(Context *ctx, Image image, int style) {
    Image gray = rasto_grayscale(ctx, image);
    switch (style) {
    case 0:
        return rasto_dither(ctx, rasto_enhance_gray(ctx, gray), 1);
    case 1:
        return rasto_dither(ctx, rasto_sharpen(ctx, tone(ctx, gray, 0.9, 1.25), 0), 1);
    case 2:
        return rasto_dither(ctx, rasto_sharpen(ctx, tone(ctx, gray, 1.15, 1.12), 0), 0);
    case 3: {
        int64_t sum = 0;
        for (int y = 0; y < gray.rows; ++y)
            for (int x = 0; x < gray.cols; ++x)
                sum += row_at(gray, y)[x];
        Curve curve = tone_curve(sum > 160LL * gray.rows * gray.cols ? 1.2 : 0.8, 1.0);
        return diffuse(ctx, gray, sierra, sizeof sierra / sizeof *sierra, 32, 3, 5, 3, &curve);
    }
    case 4:
        return rasto_dither(ctx, tone(ctx, gray, 1.5, 1.0), 0);
    case 5: {
        Image expanded = rasto_erode(ctx, gray);
        for (int y = 0; y < gray.rows; ++y)
            for (int x = 0; x < gray.cols; ++x)
                row_at(expanded, y)[x] = (3 * row_at(gray, y)[x] + 2 * row_at(expanded, y)[x] + 2) / 5;
        return rasto_dither(ctx, rasto_sharpen(ctx, expanded, 0), 0);
    }
    }
    invalid("unknown print style");
    return image;
}

Bytes rasto_pack_mono(Context *ctx, Image binary) {
    if (binary.channels != 1)
        invalid("packing requires binary Gray8");
    const size_t stride = (binary.cols + 7) / 8;
    Bytes bytes = {rasto_allocate(ctx, binary.rows, stride), stride * binary.rows};
    for (int y = 0; y < binary.rows; ++y) {
        uchar *dst = bytes.data + stride * y;
        const uchar *src = row_at(binary, y);
        for (int x = 0; x < binary.cols; ++x) {
            if (src[x] == 0)
                dst[x / 8] |= (uchar)(0x80 >> (x % 8));
            else if (src[x] != 255)
                invalid("packing requires values 0 and 255");
        }
    }
    return bytes;
}
