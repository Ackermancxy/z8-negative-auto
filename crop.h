#ifndef NEG_CROP_H
#define NEG_CROP_H

#include "sample.h"

enum { NEG_CROP_BUFFER = 12288, NEG_CROP_FLUSH = 8192 };
typedef struct NegCrop {
    NegRect bounds;
    uint32_t length;
    unsigned width, height, nbits, mcus;
    uint32_t bits;
    int dc[3];
    bool writing_mcu, ready, complete;
    uint8_t data[NEG_CROP_BUFFER];
} NegCrop;

bool neg_crop_prepare(NegCrop *crop, const NegJpegReader *jpeg, NegRect bounds);
bool neg_crop_header(NegCrop *crop, const NegJpegReader *jpeg);
unsigned char neg_crop_block(void *context, unsigned component, const short *coefficients);
bool neg_crop_end(NegCrop *crop);

#endif
