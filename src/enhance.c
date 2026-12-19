#include "internal.h"
Image rasto_grayscale(Context *ctx, Image image) {
    if (image.channels == 1)
        return image;
    Image src = white(ctx, image);
    Image out = rasto_create(ctx, dimensions(src), 1);
    for (int y = 0; y < src.rows; ++y) {
        uchar *p = row_at(src, y);
        for (int x = 0; x < src.cols; ++x, p += 3)
            row_at(out, y)[x] = (3735 * p[0] + 19235 * p[1] + 9798 * p[2] + 16384) >> 15;
    }
    return out;
}

Image rasto_sharpen(Context *ctx, Image image, int strength) {
    if (strength != 0 && strength != 1)
        invalid("unknown sharpening strength");
    Image src = white(ctx, image);
    Image out = rasto_create(ctx, dimensions(src), src.channels);
    int n = src.channels, width = n * src.cols;
    for (int y = 0; y < src.rows; ++y) {
        uchar *a = row_at(src, max(0, y - 1)), *b = row_at(src, y),
              *c = row_at(src, min(y + 1, src.rows - 1));
        uchar *d = row_at(out, y);
        for (int x = 0; x < width; ++x) {
            int l = x < n ? x : x - n, r = x + n >= width ? x : x + n;
            int value = 5 * b[x] - b[l] - b[r] - a[x] - c[x];
            if (strength == 1)
                value += 4 * b[x] - a[l] - a[r] - c[l] - c[r];
            d[x] = saturate(value);
        }
    }
    return out;
}

Image rasto_erode(Context *ctx, Image src) {
    Image out = rasto_create(ctx, dimensions(src), 1);
    for (int y = 0; y < src.rows; ++y) {
        uchar *a = row_at(src, max(0, y - 1)), *b = row_at(src, y),
              *c = row_at(src, min(y + 1, src.rows - 1));

        uchar left = min(a[0], min(b[0], c[0])), center = left;
        for (int x = 0; x < src.cols; ++x) {
            int i = min(x + 1, src.cols - 1);
            uchar right = min(a[i], min(b[i], c[i]));
            row_at(out, y)[x] = min(left, min(center, right));
            left = center;
            center = right;
        }
    }
    return out;
}

// CLAHE extends partial tiles by reflecting without repeating the edge pixel.
static int reflect(int i, int length) {
    if (length == 1)
        return 0;
    return i < length ? i : 2 * length - 2 - i;
}
typedef struct {
    uchar values[256];
} Lut;
static Lut histogram(Image gray, int left, int top, int width, int height, int clip) {
    int bins[256] = {0};
    for (int y = top; y < top + height; ++y) {
        const uchar *row = row_at(gray, reflect(y, gray.rows));
        for (int x = left; x < left + width; ++x)
            ++bins[row[reflect(x, gray.cols)]];
    }
    const int limit = max(1, (int)((double)(clip)*width * height / 256));
    int excess = 0;
    for (int i = 0; i < 256; ++i) {
        excess += max(0, bins[i] - limit);
        bins[i] = min(bins[i], limit);
    }
    int residual = excess % 256;
    if (residual)
        for (int i = 0, step = 256 / residual; residual > 0; i += step, --residual)
            ++bins[i];
    Lut lut;
    int total = 0;
    float scale = 255.f / (width * height);
    for (int i = 0; i < 256; ++i) {
        total += bins[i] + excess / 256;
        lut.values[i] = lrint(total * scale);
    }
    return lut;
}
typedef struct {
    int lo, hi;
    float w;
} Tile;
static Tile tile(int x, int width, int count) {
    float pos = x * (1.f / width) - 0.5f;
    int lo = (int)(floor(pos));
    return (Tile){max(0, lo), min(count - 1, lo + 1), pos - lo};
}

// Separable Gaussian with replicated borders. The illumination estimate uses
// 8-bit fixed-point coefficients with rounding error carried toward the center.
static Image blur(Context *ctx, Image src, int radius, double sigma, bool fixed) {
    float *weights = rasto_allocate(ctx, 2 * radius + 1, sizeof *weights);
    double sum = 0;
    for (int i = -radius; i <= radius; ++i)
        sum += exp(-0.5 * i * i / (sigma * sigma));
    double error = 0;
    int used = 0;
    for (int i = 0; i <= radius; ++i) {
        double w = exp(-0.5 * (radius - i) * (radius - i) / (sigma * sigma)) / sum;
        if (fixed) {
            double scaled = w * 256 + error;
            int q = i == radius ? 256 - 2 * used : (int)(lrint(scaled));
            error = scaled - q;
            used += q;
            w = q / 256.;
        }
        weights[i] = weights[2 * radius - i] = (float)(w);
    }
    Image out = rasto_create(ctx, dimensions(src), 1);
    int rows = min(src.rows, 2 * radius + 1);
    float *ring = rasto_allocate(ctx, rows * src.cols, sizeof *ring),
          *acc = rasto_allocate(ctx, src.cols, sizeof *acc);
    int next = 0;
    for (int y = 0; y < src.rows; ++y) {
        for (; next <= min(src.rows - 1, y + radius); ++next) {
            float *line = ring + (next % rows) * src.cols;
            uchar *p = row_at(src, next);
            for (int x = 0; x < src.cols; ++x) {
                float v = 0;
                for (int i = -radius; i <= radius; ++i)
                    v += weights[i + radius] * p[clamp(x + i, 0, src.cols - 1)];
                line[x] = v;
            }
        }
        memset(acc, 0, src.cols * sizeof *acc);
        for (int i = -radius; i <= radius; ++i) {
            float *line = ring + (clamp(y + i, 0, src.rows - 1) % rows) * src.cols;
            for (int x = 0; x < src.cols; ++x)
                acc[x] += weights[i + radius] * line[x];
        }
        for (int x = 0; x < src.cols; ++x)
            row_at(out, y)[x] = fixed ? (int)(acc[x] + 0.5f) : lrint(acc[x]);
    }
    return out;
}

static float blend(const Lut *tables, int nx, Tile u, uchar p, int j) {
    return tables[j * nx + u.lo].values[p] * (1 - u.w) + tables[j * nx + u.hi].values[p] * u.w;
}
Image rasto_local_contrast(Context *ctx, Image image, int contrast) {
    Image gray = rasto_grayscale(ctx, image);
    if (contrast != 0 && contrast != 1)
        invalid("unknown contrast mode");
    bool solid = true;
    for (int y = 0; y < gray.rows && solid; ++y)
        for (int x = 0; x < gray.cols; ++x)
            if (row_at(gray, y)[x] != gray.data[0]) {
                solid = false;
                break;
            }
    if (solid)
        return gray;
    bool ink = contrast == 1;
    int tiles = ink ? 10 : 8;
    int nx = clamp(gray.cols / 16, 1, tiles), ny = clamp(gray.rows / 16, 1, tiles);
    bool pad = gray.cols % nx || gray.rows % ny;
    int w = gray.cols / nx + pad, h = gray.rows / ny + pad;
    Lut *tables = rasto_allocate(ctx, nx * ny, sizeof *tables);
    for (int y = 0; y < ny; ++y)
        for (int x = 0; x < nx; ++x)
            tables[y * nx + x] = histogram(gray, x * w, y * h, w, h, ink ? 4 : 2);
    Image out = rasto_create(ctx, dimensions(gray), 1);
    for (int y = 0; y < gray.rows; ++y) {
        Tile v = tile(y, h, ny);
        for (int x = 0; x < gray.cols; ++x) {
            Tile u = tile(x, w, nx);
            uchar p = row_at(gray, y)[x];

            row_at(out, y)[x] =
                lrint(blend(tables, nx, u, p, v.lo) * (1 - v.w) + blend(tables, nx, u, p, v.hi) * v.w);
        }
    }
    return ink ? rasto_erode(ctx, out) : out;
}
Image rasto_scan_binary(Context *ctx, Image image) {
    Image gray = rasto_grayscale(ctx, image);
    Image out = blur(ctx, gray, 27, 8.6, false);
    for (int y = 0; y < gray.rows; ++y)
        for (int x = 0; x < gray.cols; ++x)
            row_at(out, y)[x] = row_at(gray, y)[x] > row_at(out, y)[x] - 10 ? 255 : 0;
    return out;
}
Image rasto_enhance_gray(Context *ctx, Image image) {
    return rasto_sharpen(ctx, rasto_local_contrast(ctx, image, 0), 0);
}
Image rasto_scan_enhance(Context *ctx, Image image) {
    Image gray = rasto_grayscale(ctx, image);
    Image small = rasto_resize(ctx, gray, (Size){max(1, gray.cols / 8), max(1, gray.rows / 8)});
    Image background = rasto_resize(ctx, blur(ctx, small, 12, 4, true), dimensions(gray));
    Image normalized = rasto_create(ctx, dimensions(gray), 1);
    for (int y = 0; y < gray.rows; ++y)
        for (int x = 0; x < gray.cols; ++x)
            row_at(normalized, y)[x] =
                saturate(row_at(gray, y)[x] * 235 / max(16, row_at(background, y)[x]));
    return rasto_enhance_gray(ctx, normalized);
}
