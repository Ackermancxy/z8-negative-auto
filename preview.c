#include "preview.h"
#include "linear.h"
#include "crop.h"

enum { MCU_RESERVE = 4096, MCU_SLICE = 2048, ROW_SLICE = 24 };

/* 6 blocks × 64 coefficients × (16 prefix + 16 value bits), with byte
 * stuffing and restart/prefetch space, is under the per-MCU reserve. */
typedef struct {
    uint32_t sum[3];
    uint16_t n;
} Cell;

static Cell cells[NEG_PREVIEW_MAX_W * NEG_PREVIEW_MAX_H];

static uint16_t word(const uint8_t *p, bool le)
{
    return (uint16_t)(le ? p[0] | (unsigned)p[1] << 8 : (unsigned)p[0] << 8 | p[1]);
}

static uint32_t dword(const uint8_t *p, bool le)
{
    uint32_t a = word(p, le), b = word(p + 2, le);
    return le ? a | b << 16 : a << 16 | b;
}

static bool tiff_tag(const uint8_t *data, size_t n, size_t ifd, bool le,
                     unsigned tag, unsigned type, unsigned count, uint32_t *value)
{
    if (ifd < 8u || ifd > n - 2u) return false;
    size_t entries = word(data + ifd, le);
    if (entries > (n - ifd - 2u) / 12u) return false;
    const uint8_t *p = data + ifd + 2u;
    for (size_t i = 0; i < entries; ++i, p += 12u) {
        if (word(p, le) == tag && word(p + 2u, le) == type && dword(p + 4u, le) == count) {
            *value = dword(p + 8u, le);
            return true;
        }
    }
    return false;
}

static uint64_t exif_time(NegJpegReader *jpeg, const uint8_t *data, size_t n)
{
    if (n < 26u || data[0] != 'E' || data[1] != 'x' || data[2] != 'i' ||
        data[3] != 'f' || data[4] || data[5]) return 0;
    data += 6u;
    n -= 6u;
    bool le = data[0] == 'I' && data[1] == 'I';
    if ((!le && !(data[0] == 'M' && data[1] == 'M')) || word(data + 2, le) != 42u) return 0;
    size_t ifd = dword(data + 4u, le);
    uint32_t inner, offset;
    if (tiff_tag(data, n, ifd, le, 0x0112u, 3u, 1u, &offset)) {
        unsigned orientation = le ? offset & 65535u : offset >> 16;
        if (orientation >= 1u && orientation <= 8u) jpeg->orientation = (uint8_t)orientation;
    }
    if (!(tiff_tag(data, n, ifd, le, 0x8769u, 4u, 1u, &inner) &&
          tiff_tag(data, n, inner, le, 0x9003u, 2u, 20u, &offset)) &&
        !tiff_tag(data, n, ifd, le, 0x132u, 2u, 20u, &offset)) return 0;
    if (offset > n - 20u || data[offset + 19u]) return 0;
    const uint8_t *s = data + offset;
    uint64_t time = 0;
    for (unsigned i = 0; i < 19u; ++i) {
        if (i == 4u || i == 7u || i == 10u || i == 13u || i == 16u) {
            if (s[i] != (i == 10u ? ' ' : ':')) return 0;
        } else {
            if (s[i] < '0' || s[i] > '9') return 0;
            time = time * 10u + (uint64_t)(s[i] - '0');
        }
    }
    return time;
}

void neg_jpeg_reset(NegJpegReader *jpeg)
{
    jpeg->position = jpeg->header_size = jpeg->header_at = 0;
    jpeg->time = 0;
    jpeg->orientation = 1;
    jpeg->crop = 0;
    jpeg->x = jpeg->y = jpeg->rows_done = 0;
    jpeg->scan = jpeg->started = jpeg->eoi = jpeg->padded = false;
}

NegJpegResult neg_jpeg_header(NegJpegReader *jpeg, const uint8_t *data, size_t size)
{
    if (!jpeg->header_size) {
        if (size < 2u) return JPEG_MORE;
        if (data[0] != 0xffu || data[1] != 0xd8u) return JPEG_INVALID;
        jpeg->header[0] = 0xffu;
        jpeg->header[1] = 0xd8u;
        jpeg->position = jpeg->header_size = 2u;
    }
    while (jpeg->position < size) {
        size_t at = jpeg->position;
        if (data[at++] != 0xffu) return JPEG_INVALID;
        while (at < size && data[at] == 0xffu) ++at;
        if (size - at < 3u) return JPEG_MORE;
        unsigned marker = data[at++];
        size_t length = word(data + at, false);
        if (length < 2u || !marker || marker == 0xd8u || marker == 0xd9u ||
            (marker >= 0xd0u && marker <= 0xd7u)) return JPEG_INVALID;
        if (marker >= 0xc1u && marker <= 0xcfu && marker != 0xc4u) return JPEG_FORMAT;
        if (length > size - at) return JPEG_MORE;
        if (marker == 0xc0u && length >= 8u) {
            unsigned w = word(data + at + 5u, false), h = word(data + at + 3u, false);
            jpeg->reduced = w > 512u || h > 512u;
        }
        if (marker == 0xe1u && !jpeg->time) {
            jpeg->time = exif_time(jpeg, data + at + 2u, length - 2u);
        }
        if (marker == 0xc0u || marker == 0xc4u || marker == 0xdbu ||
            marker == 0xddu || marker == 0xdau) {
            if (length + 2u > sizeof(jpeg->header) - jpeg->header_size) return JPEG_INVALID;
            jpeg->header[jpeg->header_size++] = 0xffu;
            jpeg->header[jpeg->header_size++] = (uint8_t)marker;
            for (size_t i = 0; i < length; ++i) jpeg->header[jpeg->header_size++] = data[at + i];
        }
        jpeg->position = at + length;
        if (marker == 0xdau) {
            jpeg->scan = true;
            return JPEG_READY;
        }
    }
    return JPEG_MORE;
}

static unsigned char fill(unsigned char *out, unsigned char requested,
                          unsigned char *received, void *context)
{
    NegJpegReader *jpeg = context;
    unsigned n = 0;
    while (n < requested && jpeg->header_at < jpeg->header_size)
        out[n++] = jpeg->header[jpeg->header_at++];
    while (n < requested && jpeg->position < jpeg->limit)
        out[n++] = jpeg->input[jpeg->position++];
    *received = (uint8_t)n;
    if (n || !jpeg->final || !jpeg->eoi || jpeg->padded) return (uint8_t)(n == 0u);
    /* picojpeg may prefetch beyond the real EOI on the final block. */
    jpeg->padded = true;
    out[0] = 0xffu;
    out[1] = 0xd9u;
    *received = 2u;
    return 0;
}

static uint8_t to_code(unsigned value)
{
    unsigned a = 0, b = 255;
    while (b - a > 1u) {
        unsigned middle = (a + b) / 2u;
        if (linear_code[middle] < value) a = middle;
        else b = middle;
    }
    return (uint8_t)(value - linear_code[a] <= linear_code[b] - value ? a : b);
}

static void collect(NegJpegReader *jpeg)
{
    const pjpeg_image_info_t *info = &jpeg->info;
    unsigned w = (unsigned)info->m_width, h = (unsigned)info->m_height;
    unsigned unit = jpeg->reduced ? 8u : 1u;
    for (unsigned py = 0; py < (unsigned)info->m_MCUHeight && jpeg->y + py < h; py += unit) {
        for (unsigned px = 0; px < (unsigned)info->m_MCUWidth && jpeg->x + px < w; px += unit) {
            unsigned at = (py / 8u) * 128u + (px / 8u) * 64u + (py % 8u) * 8u + px % 8u;
            unsigned x = (jpeg->x + px) / unit / jpeg->step;
            unsigned y = (jpeg->y + py) / unit / jpeg->step;
            Cell *c = &cells[y * jpeg->width + x];
            unsigned r = info->m_pMCUBufR[at];
            c->sum[0] += linear_code[r];
            c->sum[1] += linear_code[info->m_comps == 1 ? r : info->m_pMCUBufG[at]];
            c->sum[2] += linear_code[info->m_comps == 1 ? r : info->m_pMCUBufB[at]];
            ++c->n;
        }
    }
}

NegJpegResult neg_jpeg_step(NegJpegReader *jpeg, const uint8_t *data, size_t size,
                            bool final, NegPreview *image)
{
    if (!jpeg->scan || jpeg->position > size) return JPEG_INVALID;
    jpeg->input = data;
    jpeg->limit = size;
    /* Retain the last byte before compaction so a split EOI is recognized. */
    for (size_t i = jpeg->position ? jpeg->position - 1u : 0u; !jpeg->eoi && i + 1u < size; ++i) {
        if (data[i] == 0xffu && data[i + 1u] == 0xd9u) jpeg->eoi = true;
    }
    jpeg->final = final || jpeg->eoi;
    if (!jpeg->started) {
        if (!jpeg->final && size - jpeg->position < MCU_RESERVE) return JPEG_MORE;
        pjpeg_set_block_callback(0, 0);
        unsigned rc = pjpeg_decode_init(&jpeg->info, fill, jpeg, (uint8_t)jpeg->reduced);
        if (rc || jpeg->info.m_width < 32 || jpeg->info.m_height < 32) return JPEG_INVALID;
        unsigned unit = jpeg->reduced ? 8u : 1u;
        unsigned w = ((unsigned)jpeg->info.m_width + unit - 1u) / unit;
        unsigned h = ((unsigned)jpeg->info.m_height + unit - 1u) / unit;
        unsigned max = w > h ? w : h;
        jpeg->step = (max + NEG_PREVIEW_MAX_W - 1u) / NEG_PREVIEW_MAX_W;
        jpeg->width = (w + jpeg->step - 1u) / jpeg->step;
        jpeg->height = (h + jpeg->step - 1u) / jpeg->step;
        if (jpeg->crop) {
            if (!neg_crop_header(jpeg->crop, jpeg)) return JPEG_FORMAT;
            pjpeg_set_block_callback(neg_crop_block, jpeg->crop);
        } else {
            for (unsigned i = 0; i < jpeg->width * jpeg->height; ++i) cells[i] = (Cell){0};
        }
        jpeg->started = true;
    }
    unsigned w = (unsigned)jpeg->info.m_width, h = (unsigned)jpeg->info.m_height;
    unsigned slice = jpeg->crop ? 96u : MCU_SLICE;
    for (unsigned i = 0; i < slice && jpeg->y < h; ++i) {
        if (!jpeg->final && size - jpeg->position < MCU_RESERVE) return JPEG_MORE;
        if (jpeg->crop) {
            NegCrop *c = jpeg->crop;
            if (c->length >= NEG_CROP_FLUSH) return JPEG_PAUSE;
            c->writing_mcu = jpeg->x >= c->bounds.left && jpeg->x < c->bounds.right &&
                             jpeg->y >= c->bounds.top && jpeg->y < c->bounds.bottom;
            c->mcus += c->writing_mcu;
        }
        if (pjpeg_decode_mcu()) return JPEG_INVALID;
        if (!jpeg->crop) collect(jpeg);
        jpeg->x += (unsigned)jpeg->info.m_MCUWidth;
        if (jpeg->x >= w) {
            jpeg->x = 0;
            jpeg->y += (unsigned)jpeg->info.m_MCUHeight;
        }
    }
    if (jpeg->y < h) return JPEG_PAUSE;
    if (!jpeg->eoi) return final ? JPEG_INVALID : JPEG_MORE;
    if (jpeg->crop) return neg_crop_end(jpeg->crop) ? JPEG_READY : JPEG_INVALID;
    unsigned end = jpeg->rows_done + ROW_SLICE;
    if (end > jpeg->height) end = jpeg->height;
    for (; jpeg->rows_done < end; ++jpeg->rows_done) {
        for (unsigned x = 0; x < jpeg->width; ++x) {
            unsigned i = jpeg->rows_done * jpeg->width + x;
            const Cell *c = &cells[i];
            if (!c->n) return JPEG_INVALID;
            for (unsigned channel = 0; channel < 3u; ++channel)
                image->rgb[3u * i + channel] = to_code((c->sum[channel] + c->n / 2u) / c->n);
        }
    }
    if (end != jpeg->height) return JPEG_PAUSE;
    image->width = jpeg->width;
    image->height = jpeg->height;
    return JPEG_READY;
}
