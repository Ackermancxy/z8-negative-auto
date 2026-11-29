#ifndef NEG_METER_H
#define NEG_METER_H
#include "preview.h"

enum { METER_ONE = 4096 };
typedef struct {
    uint16_t span[3];
    uint16_t anchor, shadow, highlight, texture;
    int16_t neutral[3][3]; /* positive density coordinates: bright, mid, dark */
    uint16_t confidence;   /* 0..4096, before the 0.5 Cast Removal slider */
    uint8_t bands;
} NegMeter;

void neg_meter(const NegPreview *image, const uint8_t base[3], NegMeter *out);
#endif
