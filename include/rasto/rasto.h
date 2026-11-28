#ifndef RASTO_C_V1_H
#define RASTO_C_V1_H
#include <stddef.h>
#include <stdint.h>
#if defined(_WIN32) && defined(RASTO_EXPORTS)
#define RASTO_API __declspec(dllexport)
#elif defined(__GNUC__)
#define RASTO_API __attribute__((visibility("default")))
#else
#define RASTO_API
#endif
#if defined(_WIN32)
#define RASTO_CALL __cdecl
#else
#define RASTO_CALL
#endif
#ifdef __cplusplus
extern "C" {
#endif

typedef struct rasto_image_v1 rasto_image_v1;
typedef struct rasto_bytes_v1 rasto_bytes_v1;
typedef int32_t rasto_status_v1;
enum { RASTO_OK = 0, RASTO_INVALID = 1, RASTO_NO_MEMORY = 2, RASTO_FAILURE = 3 };
enum { RASTO_PNG = 1, RASTO_JPEG = 2 };

/* The v1 layout and numeric identifiers are frozen. Zero unused fields.
   Unknown operations are rejected. A batch executes in array order. */
typedef struct rasto_op_v1 {
    int32_t code;
    int32_t a, b, c, d;
    double degrees;
} rasto_op_v1;
enum {
    RASTO_MIRROR = 1,    /* a: 0 horizontal, 1 vertical */
    RASTO_ROTATE = 2,    /* degrees: clockwise */
    RASTO_TURN = 3,      /* a: signed clockwise quarter turns */
    RASTO_CROP = 4,      /* a,b,c,d: x,y,width,height */
    RASTO_RESIZE = 5,    /* a,b: width,height */
    RASTO_ORIENT = 6,    /* a: EXIF 1..8 */
    RASTO_FLATTEN = 7,   /* a,b,c: matte red,green,blue 0..255 */
    RASTO_TRANSFORM = 8, /* a,b: size; c: turns; d: flip bits 1=horizontal, 2=vertical */
    RASTO_SHARPEN = 9,   /* a: 0 light, 1 strong */
    RASTO_CONTRAST = 10, /* a: 0 normal, 1 ink */
    RASTO_SCAN_BINARY = 11,
    RASTO_ENHANCE_GRAY = 12,
    RASTO_SCAN_ENHANCE = 13,
    RASTO_DITHER = 14, /* a: 0 Floyd, 1 JJN, 2 Sierra, 3 Stevenson-Arce */
    RASTO_PRINT =
        15, /* a: 0 enhanced JJN, 1 tattoo, 2 Floyd+, 3 Sierra gamma, 4 copybook, 5 dark text */
    RASTO_GRAYSCALE = 16
};

RASTO_API uint32_t RASTO_CALL rasto_v1_abi_version(void);
/* Diagnostic for the most recent status-returning call on this thread. */
RASTO_API const char *RASTO_CALL rasto_v1_last_error(void);
/* Each successful output handle is newly owned. Failed calls clear *out.
   Input memory is borrowed for the duration of the call only. */
RASTO_API rasto_status_v1 RASTO_CALL rasto_v1_decode(const uint8_t *data, size_t size, int32_t auto_orient,
                                          rasto_image_v1 **out);
/* channels: 1 Gray, 3 BGR, 4 straight BGRA. Copies active pixels from each row. */
RASTO_API rasto_status_v1 RASTO_CALL rasto_v1_from_pixels(const uint8_t *data, size_t size, int32_t width,
                                               int32_t height, int32_t channels, size_t stride,
                                               rasto_image_v1 **out);
RASTO_API rasto_status_v1 RASTO_CALL rasto_v1_apply(const rasto_image_v1 *image, const rasto_op_v1 *ops,
                                         size_t count, rasto_image_v1 **out);
RASTO_API rasto_status_v1 RASTO_CALL rasto_v1_encode(const rasto_image_v1 *image, int32_t encoding,
                                          int32_t jpeg_quality, rasto_bytes_v1 **out);
RASTO_API rasto_status_v1 RASTO_CALL rasto_v1_pack(const rasto_image_v1 *image, rasto_bytes_v1 **out);
/* A borrowed read-only view, valid until the image handle is destroyed.
   Only width*channels bytes at data+y*stride belong to each row of a view. */
RASTO_API rasto_status_v1 RASTO_CALL rasto_v1_pixels(const rasto_image_v1 *image, const uint8_t **data,
                                          int32_t *width, int32_t *height, int32_t *channels,
                                          size_t *stride);
/* Borrowed bytes remain valid until rasto_v1_bytes_free. Null handle gives
   NULL data and zero size. Both free functions accept NULL. */
RASTO_API const uint8_t *RASTO_CALL rasto_v1_bytes_data(const rasto_bytes_v1 *bytes);
RASTO_API size_t RASTO_CALL rasto_v1_bytes_size(const rasto_bytes_v1 *bytes);
RASTO_API void RASTO_CALL rasto_v1_bytes_free(rasto_bytes_v1 *bytes);
RASTO_API void RASTO_CALL rasto_v1_image_free(rasto_image_v1 *image);
#ifdef __cplusplus
}
#endif
#endif
