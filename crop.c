#include "crop.h"

static unsigned trim_start(unsigned x, unsigned mcu)
{
    return x / mcu * mcu;
}

static unsigned trim_end(unsigned x, unsigned max, unsigned mcu)
{
    unsigned rounded = (x + mcu - 1u) / mcu * mcu;
    return rounded < max ? rounded : max;
}

bool neg_crop_prepare(NegCrop *c, const NegJpegReader *jpeg, NegRect b)
{
    unsigned unit = jpeg->step * (jpeg->reduced ? 8u : 1u);
    unsigned w = (unsigned)jpeg->info.m_width, h = (unsigned)jpeg->info.m_height;
    unsigned mw = (unsigned)jpeg->info.m_MCUWidth, mh = (unsigned)jpeg->info.m_MCUHeight;
    if (!unit || !mw || !mh || b.left >= b.right || b.top >= b.bottom ||
        b.right > jpeg->width || b.bottom > jpeg->height) return false;
    c->bounds = (NegRect){trim_start(b.left * unit, mw), trim_start(b.top * unit, mh),
        trim_end(b.right * unit, w, mw), trim_end(b.bottom * unit, h, mh)};
    if (c->bounds.left >= c->bounds.right || c->bounds.top >= c->bounds.bottom) return false;
    c->width = c->bounds.right - c->bounds.left;
    c->height = c->bounds.bottom - c->bounds.top;
    if (c->width < 32u || c->height < 32u || (c->width == w && c->height == h)) return false;
    c->length = c->nbits = c->bits = c->mcus = 0;
    c->ready = c->complete = c->writing_mcu = false;
    for (unsigned i = 0; i < 3; ++i) c->dc[i] = 0;
    return true;
}

static bool byte(NegCrop *c, unsigned b)
{
    if (c->length == sizeof(c->data)) return false;
    c->data[c->length++] = (uint8_t)b;
    return true;
}

static bool payload(NegCrop *c, const uint8_t *data, unsigned n)
{
    for (unsigned i = 0; i < n; ++i) {
        if (!byte(c, data[i])) return false;
    }
    return true;
}

static bool huffman_tables(NegCrop *c)
{
    static const uint8_t dc[] = {255, 196, 0, 31, 0, 0, 0, 0, 12, 0, 0, 0, 0,
        0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11};
    static const uint8_t ac[] = {255, 196, 0, 181, 16, 0, 0, 0, 0, 0, 0, 0, 162,
        0, 0, 0, 0, 0, 0, 0, 0, 0, 240};
    if (!payload(c, dc, sizeof(dc)) || !payload(c, ac, sizeof(ac))) return false;
    for (unsigned run = 0; run < 16u; ++run)
        for (unsigned size = 1; size <= 10u; ++size)
            if (!byte(c, run * 16u + size)) return false;
    return true;
}

bool neg_crop_header(NegCrop *c, const NegJpegReader *j)
{
    const uint8_t *h = j->header;
    if (c->bounds.right > (unsigned)j->info.m_width || c->bounds.bottom > (unsigned)j->info.m_height ||
        c->bounds.left % (unsigned)j->info.m_MCUWidth || c->bounds.top % (unsigned)j->info.m_MCUHeight)
        return false;
    /* Minimal JFIF and a small fresh EXIF orientation tag. Embedded thumbnails
     * and old image dimensions would describe a different image. */
    static const uint8_t start[] = {255, 216, 255, 224, 0, 16, 'J','F','I','F',0,1,1,0,0,1,0,1,0,0};
    uint8_t orientation[] = {255,225,0,34,'E','x','i','f',0,0,'I','I',42,0,8,0,0,0,1,0,
        18,1,3,0,1,0,0,0,j->orientation,0,0,0,0,0,0,0};
    if (!payload(c, start, sizeof(start)) ||
        (j->orientation > 1u && !payload(c, orientation, sizeof(orientation)))) return false;
    for (unsigned i = 2; i + 4u <= j->header_size;) {
        unsigned marker = h[i + 1u], size = (unsigned)h[i + 2u] * 256u + h[i + 3u] + 2u;
        if (size < 4u || i + size > j->header_size) return false;
        if (marker == 0xdbu) {
            if (!payload(c, h + i, size)) return false;
        } else if (marker == 0xc0u) {
            unsigned offset = c->length;
            if (size < 13u || !payload(c, h + i, size)) return false;
            c->data[offset + 5u] = (uint8_t)(c->height >> 8);
            c->data[offset + 6u] = (uint8_t)c->height;
            c->data[offset + 7u] = (uint8_t)(c->width >> 8);
            c->data[offset + 8u] = (uint8_t)c->width;
        } else if (marker == 0xdau) {
            unsigned n = h[i + 4u];
            if ((n != 1u && n != 3u) || size != 8u + 2u * n || !huffman_tables(c)) return false;
            unsigned offset = c->length;
            if (!payload(c, h + i, size)) return false;
            for (unsigned k = 0; k < n; ++k) c->data[offset + 6u + k * 2u] = 0;
            c->ready = true;
            return true;
        }
        i += size;
    }
    return false;
}

static bool emit_bits(NegCrop *c, unsigned value, unsigned n)
{
    c->bits = (c->bits << n) | value;
    c->nbits += n;
    while (c->nbits >= 8u) {
        c->nbits -= 8u;
        unsigned b = (c->bits >> c->nbits) & 255u;
        if (!byte(c, b) || (b == 255u && !byte(c, 0))) return false;
    }
    return true;
}

static unsigned category(int v)
{
    unsigned size = 0, u = (unsigned)(v < 0 ? -v : v);
    while (u) {
        ++size;
        u >>= 1;
    }
    return size;
}

static bool amplitude(NegCrop *c, int v, unsigned size)
{
    unsigned value = (unsigned)(v < 0 ? v - 1 : v) & ((1u << size) - 1u);
    return emit_bits(c, value, size);
}

unsigned char neg_crop_block(void *context, unsigned component, const short *coefficients)
{
    NegCrop *c = context;
    if (!c->writing_mcu) return 0;
    if (component >= 3u) return 1;
    int delta = coefficients[0] - c->dc[component];
    c->dc[component] = coefficients[0];
    unsigned size = category(delta), run = 0;
    if (size > 11u || !emit_bits(c, size, 4) || !amplitude(c, delta, size)) return 1;
    for (unsigned i = 1; i < 64; ++i) {
        if (!coefficients[i]) {
            ++run;
            continue;
        }
        while (run >= 16u) {
            if (!emit_bits(c, 1u, 8)) return 1;
            run -= 16u;
        }
        size = category(coefficients[i]);
        if (size > 10u || !emit_bits(c, 1u + run * 10u + size, 8) ||
            !amplitude(c, coefficients[i], size)) return 1;
        run = 0;
    }
    return (unsigned char)(run && !emit_bits(c, 0, 8));
}

bool neg_crop_end(NegCrop *c)
{
    unsigned pad = (8u - c->nbits) % 8u;
    c->complete = c->ready && c->mcus && emit_bits(c, (1u << pad) - 1u, pad) &&
                  byte(c, 255u) && byte(c, 217u);
    return c->complete;
}
