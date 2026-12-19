#include "internal.h"

struct Allocation {
    void *data;
    Allocation *next;
};

void *rasto_allocate(Context *ctx, size_t count, size_t size) {
    if (!size || count > SIZE_MAX / size)
        oom();
    Allocation *a = malloc(sizeof *a);
    if (!a)
        oom();
    a->next = ctx->blocks;
    ctx->blocks = a;
    a->data = calloc(count, size);
    if (!a->data)
        oom();
    return a->data;
}

void rasto_discard_except(Context *ctx, void *keep) {
    Allocation **link = &ctx->blocks;
    while (*link) {
        Allocation *a = *link;
        if (keep && a->data == keep)
            link = &a->next;
        else {
            *link = a->next;
            free(a->data);
            free(a);
        }
    }
}

void rasto_detach(Context *ctx, void *data) {
    for (Allocation *a = ctx->blocks; a; a = a->next)
        if (a->data == data) {
            a->data = NULL;
            return;
        }
}

void rasto_check_size(Context *ctx, int64_t width, int64_t height) {
    if (width <= 0 || height <= 0 || width > 65535 || height > 65535 ||
        width * height > 64 * 1024 * 1024)
        invalid("image dimensions outside supported range");
}

Image rasto_create(Context *ctx, Size size, int channels) {
    rasto_check_size(ctx, size.width, size.height);
    if (channels != 1 && channels != 3 && channels != 4)
        invalid("expected gray, BGR or BGRA");
    size_t stride = (size_t)size.width * channels;
    uchar *data = rasto_allocate(ctx, size.height, stride);
    return (Image){size.width, size.height, channels, stride, data, data};
}
