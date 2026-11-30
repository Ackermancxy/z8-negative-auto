#ifndef NEG_PREVIEW_H
#define NEG_PREVIEW_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "vendor/picojpeg.h"

enum { NEG_PREVIEW_MAX_W = 192, NEG_PREVIEW_MAX_H = 192, NEG_JPEG_HEADER = 8192 };
typedef struct {
    unsigned width, height;
    uint8_t rgb[NEG_PREVIEW_MAX_W * NEG_PREVIEW_MAX_H * 3];
} NegPreview;

typedef enum { JPEG_MORE, JPEG_PAUSE, JPEG_READY, JPEG_INVALID, JPEG_FORMAT } NegJpegResult;
struct NegCrop;
typedef struct {
    uint8_t header[NEG_JPEG_HEADER];
    size_t header_at, header_size, position, limit;
    const uint8_t *input;
    uint64_t time;
    pjpeg_image_info_t info;
    unsigned x, y, step, width, height, rows_done;
    uint8_t orientation;
    bool scan, started, final, eoi, reduced, padded;
    struct NegCrop *crop;
} NegJpegReader;

void neg_jpeg_reset(NegJpegReader *jpeg);
NegJpegResult neg_jpeg_header(NegJpegReader *jpeg, const uint8_t *data, size_t size);
NegJpegResult neg_jpeg_step(NegJpegReader *jpeg, const uint8_t *data, size_t size,
                            bool final, NegPreview *image);

#endif
