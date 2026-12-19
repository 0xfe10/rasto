#ifndef RASTO_INTERNAL_H
#define RASTO_INTERNAL_H
#include <rasto/rasto.h>
#include <limits.h>
#include <math.h>
#include <setjmp.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

typedef uint8_t uchar;
typedef struct {
    int width, height;
} Size;
typedef struct {
    int x, y, width, height;
} Rect;
typedef struct rasto_image_v1 {
    int cols, rows, channels;
    size_t stride;
    uchar *data, *base;
} Image;
typedef struct rasto_bytes_v1 {
    uchar *data;
    size_t size;
} Bytes;

// A call owns all scratch storage until it transfers the final buffer to the caller.
// The context lives outside the setjmp frame so its fields survive codec failures.
typedef struct Allocation Allocation;
typedef struct {
    jmp_buf jump;
    Allocation *blocks;
    void (*destroy)(void *);
    void *codec;
    int status;
} Context;
void rasto_fail(Context *ctx, int status, const char *reason);
#define invalid(reason) rasto_fail(ctx, RASTO_INVALID, reason)
#define oom() rasto_fail(ctx, RASTO_NO_MEMORY, "allocation failed")
void *rasto_allocate(Context *ctx, size_t count, size_t size);
void rasto_discard_except(Context *ctx, void *keep);
void rasto_detach(Context *ctx, void *data);
void rasto_check_size(Context *ctx, int64_t width, int64_t height);
Image rasto_create(Context *ctx, Size size, int channels);
static inline Size dimensions(Image i) { return (Size){i.cols, i.rows}; }
static inline uchar *row_at(Image i, int y) { return i.data + y * i.stride; }
static inline int min(int a, int b) { return a < b ? a : b; }
static inline int max(int a, int b) { return a > b ? a : b; }
static inline int clamp(int x, int a, int b) { return min(max(x, a), b); }
static inline uchar saturate(int n) { return clamp(n, 0, 255); }
Image rasto_decode(Context *, const uchar *, size_t, bool);
Bytes rasto_encode(Context *, Image, int, int);
Image rasto_flatten(Context *, Image, const uchar *);
static inline Image white(Context *ctx, Image image) {
    return rasto_flatten(ctx, image, (uchar[]){255, 255, 255});
}
Image rasto_orient(Context *, Image, int);
Image rasto_mirror(Context *, Image, int);
Image rasto_turn(Context *, Image, int);
Image rasto_rotate(Context *, Image, double);
Image rasto_crop(Context *, Image, Rect);
Image rasto_resize(Context *, Image, Size);
Image rasto_transform(Context *, Image, rasto_op_v1);
Image rasto_grayscale(Context *, Image);
Image rasto_erode(Context *, Image);
Image rasto_sharpen(Context *, Image, int);
Image rasto_local_contrast(Context *, Image, int);
Image rasto_enhance_gray(Context *, Image);
Image rasto_scan_binary(Context *, Image);
Image rasto_scan_enhance(Context *, Image);
Image rasto_dither(Context *, Image, int);
Image rasto_print(Context *, Image, int);
Bytes rasto_pack_mono(Context *, Image);
#endif
