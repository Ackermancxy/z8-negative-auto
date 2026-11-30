#include "../sample.h"
#include "cube.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static NegPreview image;
static uint8_t bytes[256u * 1024u];
static unsigned cell_step, raw_width, raw_height;

static void report(const char *name, NegSample sample)
{
    printf("%s: %ux%u quality=%u base=%u,%u,%u patches=%u edge=%u pixels=%u span=%u\n",
           name, image.width, image.height, (unsigned)sample.quality, sample.base[0], sample.base[1],
           sample.base[2], sample.patches, sample.edge_patches, sample.pixels, sample.span_q12);
}

static void expect_lut(NegSample sampled)
{
    NegProfile profile = {.mode = NEG_COLOR, .contrast = NEG_STANDARD, .span_q12 = sampled.span_q12, .meter = sampled.meter,
                          .base = {sampled.base[0], sampled.base[1], sampled.base[2]}};
    NegCube cube;
    assert(neg_cube_begin(&cube, &profile));
    uint16_t output[3];
    neg_rgb(&cube, sampled.base, output);
    assert(output[0] == 0 && output[1] == 0 && output[2] == 0);
    uint8_t darker[3] = {(uint8_t)(sampled.base[0] / 2u), sampled.base[1], sampled.base[2]};
    neg_rgb(&cube, darker, output);
    assert(output[0] > 0 && output[1] == 0 && output[2] == 0);
    unsigned lines = 0;
    static JpegCube parsed;
    jpeg_cube_init(&parsed);
    char row[160];
    size_t used = 0;
    char chunk[777];
    for (uint32_t n; (n = neg_cube_emit(&cube, chunk, sizeof(chunk)));) {
        for (unsigned i = 0; i < n; ++i) {
            if (chunk[i] == '\n') {
                row[used] = 0;
                assert(jpeg_cube_line(&parsed, row));
                used = 0;
                ++lines;
            } else {
                assert(used + 1 < sizeof(row));
                row[used++] = chunk[i];
            }
        }
    }
    assert(lines == NEG_NODES + 4);
    assert(jpeg_cube_finish(&parsed));
    uint8_t rgb[3];
    jpeg_cube_rgb(&parsed, sampled.base[0], sampled.base[1], sampled.base[2], rgb);
    assert(rgb[0] == 0 && rgb[1] == 0 && rgb[2] == 0);
    assert(parsed.grid == 33u);
    /* Every output channel decreases monotonically with input transmission. */
    uint8_t prev[3] = {255, 255, 255};
    for (unsigned i = 0; i < 256; ++i) {
        jpeg_cube_rgb(&parsed, (uint8_t)i, (uint8_t)i, (uint8_t)i, rgb);
        for (unsigned c = 0; c < 3u; ++c) assert(rgb[c] <= prev[c]);
        memcpy(prev, rgb, sizeof(prev));
    }
}

static void synthetic(unsigned test)
{
    image.width = 160;
    image.height = 120;
    for (unsigned y = 0; y < image.height; ++y) {
        for (unsigned x = 0; x < image.width; ++x) {
            uint8_t *p = image.rgb + 3u * (y * image.width + x);
            int grain = (int)((x * 137u + y * 47u + x * y * 19u) % 9u) - 4;
            bool rebate = test == 0u ? (x >= 5u && x < 13u) || (x >= 144u && x < 156u) :
                         test == 1u && x >= 58u && x < 79u && y >= 48u && y < 74u;
            bool flare = x >= 22u && x < 40u && y >= 10u && y < 22u;
            unsigned shade = ((x * 23u + y * 11u) / 245u) % 14u;
            p[0] = (uint8_t)(154 - 6 * (int)shade + grain);
            p[1] = (uint8_t)(117 - 5 * (int)shade + grain);
            p[2] = (uint8_t)(86 - 4 * (int)shade + grain);
            if (x < 5u || x >= 156u) {
                p[0] = p[1] = p[2] = 18u;
            }
            if (rebate || flare) {
                p[0] = (uint8_t)(231 + grain);
                p[1] = (uint8_t)(179 + grain);
                p[2] = (uint8_t)(125 + grain);
                if (flare) {
                    p[0] = 255u;
                    p[1] = 249u;
                    p[2] = 242u;
                }
                if (rebate && x % 11u == 0 && y % 6u == 0) {
                    p[0] = p[1] = p[2] = 32u;
                }
            }
            if (test == 2) {
                p[0] = (uint8_t)(p[0] / 2u);
                p[1] = p[2] = p[0];
            }
        }
    }
    NegSample sampled = neg_sample(&image);
    report(test == 0 ? "rebate+grain+flare+carrier" : test == 1 ? "interior dark region only" : "neutral ordinary photo", sampled);
    if (test == 0) {
        assert(sampled.quality == NEG_SAMPLE_STABLE && sampled.rebate && !sampled.perforated);
        assert(abs(sampled.base[0] - 231) <= 2 && abs(sampled.base[1] - 179) <= 2 &&
               abs(sampled.base[2] - 125) <= 2);
        expect_lut(sampled);
    } else {
        assert(sampled.quality == NEG_SAMPLE_NO_BASE);
    }
}

static void holes_without_rail(void)
{
    image.width = 160;
    image.height = 120;
    for (unsigned y = 0; y < image.height; ++y) {
        for (unsigned x = 0; x < image.width; ++x) {
            uint8_t *p = image.rgb + 3u * (y * image.width + x);
            if (y < 9u) {
                p[0] = p[1] = p[2] = y >= 5u && (x % 17u) >= 5u && (x % 17u) <= 10u ? 250u : 18u;
            } else {
                p[0] = 239u;
                p[1] = 181u;
                p[2] = 130u;
            }
        }
    }
    NegSample sample = neg_sample(&image);
    assert(sample.perforated && !sample.rail && sample.quality == NEG_SAMPLE_NO_BASE && !sample.patches);
}

static NegJpegResult decode(const char *path, bool truncate, uint64_t *time)
{
    static NegJpegReader reader;
    neg_jpeg_reset(&reader);
    FILE *f = fopen(path, "rb");
    assert(f && fseek(f, 0, SEEK_END) == 0);
    long length = ftell(f);
    assert(length > 20 && fseek(f, 0, SEEK_SET) == 0);
    size_t remaining = (size_t)length - (truncate ? (size_t)length / 4u : 0u), loaded = 0;
    NegJpegResult result = JPEG_MORE;
    for (unsigned n = 0; n < 100000u; ++n) {
        if (result == JPEG_MORE) {
            size_t keep = reader.position;
            if (reader.scan && keep) --keep;
            memmove(bytes, bytes + keep, loaded - keep);
            loaded -= keep;
            reader.position -= keep;
            size_t take = remaining < 997u ? remaining : 997u;
            assert(take <= sizeof(bytes) - loaded);
            assert(fread(bytes + loaded, 1, take, f) == take);
            remaining -= take;
            loaded += take;
        }
        if (!reader.scan) {
            result = neg_jpeg_header(&reader, bytes, loaded);
            if (result == JPEG_MORE && remaining) continue;
            if (result != JPEG_READY) break;
        }
        result = neg_jpeg_step(&reader, bytes, loaded, !remaining, &image);
        if (result != JPEG_MORE && result != JPEG_PAUSE) break;
    }
    assert(fclose(f) == 0);
    *time = reader.time;
    if (result == JPEG_READY) {
        cell_step = reader.step * (reader.reduced ? 8u : 1u);
        raw_width = (unsigned)reader.info.m_width;
        raw_height = (unsigned)reader.info.m_height;
    }
    return result;
}

static void file_preview(const char *path)
{
    uint64_t time;
    assert(decode(path, false, &time) == JPEG_READY);
    printf("capture time %llu; ", (unsigned long long)time);
    report(path, neg_sample(&image));
    assert(decode(path, true, &time) != JPEG_READY);
}

static void dump_map(const NegSample *sample)
{
    printf("{\"width\":%u,\"height\":%u,\"step\":%u,\"base\":[%u,%u,%u],"
           "\"pixels\":%u,\"span\":%u,\"regions\":[", raw_width, raw_height, cell_step,
           sample->base[0], sample->base[1], sample->base[2], sample->pixels, sample->span_q12);
    for (unsigned i = 0; i < sample->patches; ++i) {
        const NegSampleRegion *r = &sample->regions[i];
        printf("%s{\"x\":%u,\"y\":%u,\"w\":%u,\"h\":%u,\"pixels\":%u,"
               "\"rgb\":[%u,%u,%u],\"mask\":%llu}", i ? "," : "", r->x, r->y, r->width,
               r->height, r->pixels, r->rgb[0], r->rgb[1], r->rgb[2],
               (unsigned long long)r->retained);
    }
    puts("]}");
}

static void emit_cube(NegSample s, const char *directory)
{
    NegProfile profile = {.mode = NEG_COLOR, .contrast = NEG_STANDARD,
        .base = {s.base[0], s.base[1], s.base[2]}, .span_q12 = s.span_q12, .meter = s.meter};
    NegCube cube;
    assert(neg_cube_begin(&cube, &profile));
    char name[21], out[512], chunk[4096];
    neg_filename(&profile, name);
    assert(snprintf(out, sizeof(out), "%s/%s", directory, name) > 0);
    FILE *f = fopen(out, "wb");
    assert(f);
    for (unsigned size; (size = neg_cube_emit(&cube, chunk, sizeof(chunk)));)
        assert(fwrite(chunk, 1, size, f) == size);
    assert(fclose(f) == 0);
    fprintf(stderr, "spans=%u,%u,%u anchor=%u slope=%d bands=%u confidence=%u output=%s\n",
        cube.density_span[0], cube.density_span[1], cube.density_span[2], s.meter.anchor,
        cube.slope, s.meter.bands, s.meter.confidence, out);
}

static void real_rail(const char *path, const char *output)
{
    uint64_t time;
    assert(decode(path, false, &time) == JPEG_READY);
    NegSample before = neg_sample(&image);
    assert(before.rail && before.perforated && before.quality == NEG_SAMPLE_STABLE);
    assert(before.patches >= 5u && before.base[0] >= 225u && before.base[0] <= 238u);
    assert(before.base[1] >= 145u && before.base[1] <= 165u && before.base[2] >= 61u && before.base[2] <= 85u);
    expect_lut(before);
    dump_map(&before);
    if (output) emit_cube(before, output);

    /* Add clipped light and a brighter orange distractor outside the film rail. */
    for (unsigned y = 0; y < image.height; ++y) {
        for (unsigned x = 0; x < image.width; ++x) {
            uint8_t *p = &image.rgb[3u * (y * image.width + x)];
            if (x < image.width / 6u) {
                p[0] = p[1] = p[2] = 255u;
            } else if (x > image.width / 4u && x < 3u * image.width / 4u && y > image.height / 4u &&
                       y < 3u * image.height / 4u) {
                p[0] = 247u;
                p[1] = 200u;
                p[2] = 140u;
            }
        }
    }
    NegSample after = neg_sample(&image);
    assert(after.rail && after.patches == before.patches && after.pixels == before.pixels);
    assert(!memcmp(after.base, before.base, sizeof(before.base)));
    for (unsigned j = 0; j < before.patches; ++j) {
        assert(after.regions[j].x == before.regions[j].x && after.regions[j].y == before.regions[j].y &&
               after.regions[j].retained == before.regions[j].retained);
    }

    /* Rotate the unmodified real image. The perpendicular search must still
     * sample a film rail, and the picked pixels can differ only by rounding. */
    assert(decode(path, false, &time) == JPEG_READY);
    static NegPreview rotated;
    rotated.width = image.height;
    rotated.height = image.width;
    for (unsigned y = 0; y < image.height; ++y) {
        for (unsigned x = 0; x < image.width; ++x) {
            memcpy(&rotated.rgb[3u * (x * rotated.width + y)],
                   &image.rgb[3u * (y * image.width + x)], 3u);
        }
    }
    after = neg_sample(&rotated);
    assert(after.rail && after.quality == NEG_SAMPLE_STABLE);
    for (unsigned c = 0; c < 3u; ++c)
        assert(abs((int)after.base[c] - before.base[c]) <= 2);
    fputs("Real photo: intact rail, clipped/bright-orange distractors, and 90-degree rotation PASS\n", stderr);
}

int main(int argc, char **argv)
{
    if ((argc == 3 || argc == 4) && !strcmp(argv[1], "--rail")) {
        real_rail(argv[2], argc == 4 ? argv[3] : NULL);
        return 0;
    }
    for (unsigned i = 0; i < 3; ++i) {
        synthetic(i);
    }
    holes_without_rail();
    assert(neg_sample(NULL).quality == NEG_SAMPLE_INVALID);
    for (int i = 1; i < argc; ++i) {
        file_preview(argv[i]);
    }
}
