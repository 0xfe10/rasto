#include "rasto/rasto.h"
#include <stdio.h>
#include <string.h>
#define CHECK(x)                                                                                        \
    do {                                                                                                \
        if (!(x)) {                                                                                     \
            fprintf(stderr, "line %d: %s (%s)\n", __LINE__, #x, rasto_v1_last_error());                 \
            return 1;                                                                                   \
        }                                                                                               \
    } while (0)
int main(void) {
    CHECK(rasto_v1_abi_version() == 1);
    unsigned char pixels[] = {0, 255, 99, 128, 64};
    rasto_image_v1 *src = NULL, *result = NULL, *copy = NULL;
    rasto_bytes_v1 *bytes = NULL;
    CHECK(rasto_v1_from_pixels(pixels, sizeof pixels, 2, 2, 1, 3, &src) == RASTO_OK);
    pixels[0] = 255;
    rasto_op_v1 ops[] = {{.code = RASTO_MIRROR, .a = 0}, {.code = RASTO_DITHER, .a = 0}};
    CHECK(rasto_v1_apply(src, ops, 2, &result) == RASTO_OK);
    CHECK(rasto_v1_pack(result, &bytes) == RASTO_OK);
    CHECK(rasto_v1_bytes_size(bytes) == 2 && rasto_v1_bytes_data(bytes)[0] == 0x40);
    rasto_v1_bytes_free(bytes);
    rasto_v1_image_free(result);
    CHECK(rasto_v1_encode(src, RASTO_PNG, 100, &bytes) == RASTO_OK);
    CHECK(rasto_v1_decode(rasto_v1_bytes_data(bytes), rasto_v1_bytes_size(bytes), 1, &copy) == RASTO_OK);
    rasto_v1_bytes_free(bytes);
    rasto_v1_image_free(src);
    const uint8_t *data;
    int32_t w, h, c;
    size_t stride;
    CHECK(rasto_v1_pixels(copy, &data, &w, &h, &c, &stride) == RASTO_OK && w == 2 && h == 2 && c == 1 &&
          data[0] == 0 && data[stride] == 128);
    const rasto_op_v1 coverage[] = {{.code = RASTO_MIRROR},
                                    {.code = RASTO_ROTATE, .degrees = 20},
                                    {.code = RASTO_TURN, .a = 1},
                                    {.code = RASTO_CROP, .c = 1, .d = 1},
                                    {.code = RASTO_RESIZE, .a = 3},
                                    {.code = RASTO_ORIENT, .a = 6},
                                    {.code = RASTO_FLATTEN, .a = 255, .b = 255, .c = 255},
                                    {.code = RASTO_TRANSFORM, .a = 3, .c = 1, .d = 2},
                                    {.code = RASTO_SHARPEN, .a = 1},
                                    {.code = RASTO_SHARPEN},
                                    {.code = RASTO_CONTRAST},
                                    {.code = RASTO_CONTRAST, .a = 1},
                                    {.code = RASTO_SCAN_BINARY},
                                    {.code = RASTO_ENHANCE_GRAY},
                                    {.code = RASTO_SCAN_ENHANCE},
                                    {.code = RASTO_DITHER},
                                    {.code = RASTO_DITHER, .a = 1},
                                    {.code = RASTO_DITHER, .a = 3},
                                    {.code = RASTO_PRINT},
                                    {.code = RASTO_PRINT, .a = 1},
                                    {.code = RASTO_PRINT, .a = 2},
                                    {.code = RASTO_PRINT, .a = 3},
                                    {.code = RASTO_PRINT, .a = 4},
                                    {.code = RASTO_PRINT, .a = 5}};
    for (size_t i = 0; i < sizeof coverage / sizeof coverage[0]; ++i) {
        CHECK(rasto_v1_apply(copy, &coverage[i], 1, &result) == RASTO_OK);
        rasto_v1_image_free(result);
    }
    ops[1].code = 999;
    CHECK(rasto_v1_apply(copy, ops, 2, &result) == RASTO_INVALID && result == NULL &&
          strlen(rasto_v1_last_error()) > 0);
    CHECK(rasto_v1_from_pixels(pixels, 2, 2, 2, 1, 3, &result) == RASTO_INVALID && result == NULL);
    CHECK(rasto_v1_from_pixels(pixels, SIZE_MAX, INT32_MAX, INT32_MAX, 4, SIZE_MAX, &result) ==
          RASTO_INVALID && !result);
    CHECK(rasto_v1_from_pixels(pixels, SIZE_MAX, 2, 2, 1, SIZE_MAX, &result) == RASTO_INVALID && !result);
    CHECK(rasto_v1_apply(copy, ops, SIZE_MAX, &result) == RASTO_INVALID && !result);
    CHECK(rasto_v1_pack(copy, &bytes) == RASTO_INVALID && !bytes);
    CHECK(*rasto_v1_last_error());
    CHECK(rasto_v1_apply(copy, NULL, 0, &result) == RASTO_OK);
    CHECK(!*rasto_v1_last_error());
    rasto_v1_image_free(copy);
    CHECK(rasto_v1_pixels(result, &data, &w, &h, &c, &stride) == RASTO_OK && data[stride] == 128);
    const rasto_op_v1 crop[] = {{.code = RASTO_MIRROR}, {.code = RASTO_CROP, .c = 1, .d = 2}};
    CHECK(rasto_v1_apply(result, crop, 2, &copy) == RASTO_OK);
    rasto_v1_image_free(result);
    CHECK(rasto_v1_pixels(copy, &data, &w, &h, &c, &stride) == RASTO_OK && data[stride] == 64);
    rasto_v1_image_free(copy);
    rasto_v1_image_free(NULL);
    rasto_v1_bytes_free(NULL);
    return 0;
}
