#ifndef NEG_SAMPLE_H
#define NEG_SAMPLE_H

#include "negative.h"
#include "meter.h"

enum { NEG_SAMPLE_REGIONS = 40 };

typedef enum {
    NEG_SAMPLE_INVALID, NEG_SAMPLE_NO_BASE, NEG_SAMPLE_ESTIMATED, NEG_SAMPLE_STABLE
} NegSampleQuality;

typedef struct {
    uint64_t retained;
    uint8_t x, y, width, height, rgb[3], pixels;
} NegSampleRegion;

typedef struct { unsigned left, top, right, bottom; } NegRect;

typedef struct {
    NegSampleQuality quality;
    uint8_t base[3];
    uint16_t span_q12;
    NegMeter meter;
    unsigned patches, pixels, edge_patches, spread, x, y;
    bool perforated, rail, rebate;
    NegRect picture, strip;
    unsigned crop_edges;
    NegSampleRegion regions[NEG_SAMPLE_REGIONS];
} NegSample;

NegSample neg_sample(const NegPreview *image);
#endif
