#ifndef NEGATIVE_SCAN_H
#define NEGATIVE_SCAN_H

#include <stdbool.h>
#include <stdint.h>
#include "meter.h"

enum { NEG_GRID = 33, NEG_NODES = NEG_GRID * NEG_GRID * NEG_GRID, NEG_ROLLS = 4 };
typedef enum { NEG_MONO, NEG_COLOR } NegMode;
typedef enum { NEG_SOFT, NEG_STANDARD, NEG_HARD } NegContrast;
typedef struct {
    uint8_t base[3];
    uint8_t white[3];
    uint8_t mode, roll, contrast;
    int8_t exposure, warmth, tint, saturation;
    uint16_t span_q12;
    NegMeter meter;
} NegProfile;

typedef struct {
    NegProfile profile;
    uint16_t density_span[3];
    uint16_t node_log[3][NEG_GRID];
    int32_t slope, anchor, black[3], shadow, highlight;
    int32_t cast_a[3], cast_b[3], cast_m[3], cast_s[3];
    uint32_t next;
} NegCube;

NegProfile neg_default(NegMode mode, unsigned roll);
bool neg_parse_rgb(const char *text, uint8_t values[3], bool allow_unset);
void neg_format_rgb(const uint8_t values[3], char text[12]);
bool neg_cube_begin(NegCube *cube, const NegProfile *profile);
void neg_rgb(const NegCube *cube, const uint8_t input[3], uint16_t output[3]);
uint32_t neg_cube_emit(NegCube *cube, char *out, uint32_t capacity);
void neg_filename(const NegProfile *profile, char filename[21]);

#endif
