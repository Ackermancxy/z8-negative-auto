#include "sample.h"
#include "linear.h"
#include "negative_tables.h"

enum { TILE = 6, MIN_TILES = 4, MAX_CANDIDATES = NEG_SAMPLE_REGIONS, MAX_SPREAD = 9 };

typedef struct {
    unsigned linear[3], code[3], spread, x, y, score;
    bool edge;
    NegSampleRegion region;
} Patch;

static unsigned to_code(unsigned value)
{
    unsigned a = 0, b = 255;
    while (b - a > 1u) {
        unsigned middle = (a + b) / 2u;
        if (linear_code[middle] < value) {
            a = middle;
        } else {
            b = middle;
        }
    }
    return value - linear_code[a] <= linear_code[b] - value ? a : b;
}

static void sort(unsigned *a, unsigned count)
{
    for (unsigned j = 1; j < count; ++j) {
        unsigned item = a[j], i = j;
        while (i && item < a[i - 1u]) {
            a[i] = a[i - 1u];
            --i;
        }
        a[i] = item;
    }
}

static unsigned distance(unsigned a, unsigned b)
{
    return a > b ? a - b : b - a;
}

static bool light_hole(const uint8_t *p)
{
    return p[0] >= 190u && p[1] >= 190u && p[2] >= 190u &&
           distance(p[0], p[1]) <= 25u && distance(p[1], p[2]) <= 25u &&
           distance(p[0], p[2]) <= 30u;
}

static bool inspect(const NegPreview *image, unsigned x, unsigned y, unsigned w,
                    unsigned h, bool rail, Patch *patch)
{
    unsigned sorted[3][TILE * TILE], centers[3];
    const uint8_t *samples[TILE * TILE];
    unsigned count = 0, n = w * h;
    for (unsigned j = 0; j < h; ++j) {
        for (unsigned i = 0; i < w; ++i) {
            const uint8_t *p = image->rgb + 3u * ((y + j) * image->width + x + i);
            if (p[0] >= 252u || p[1] >= 252u || p[2] >= 252u || p[2] <= 12u ||
                (rail && light_hole(p))) {
                continue;
            }
            for (unsigned c = 0; c < 3; ++c) sorted[c][count] = p[c];
            samples[count++] = p;
        }
    }
    if (count + 1u < n) return false;
    *patch = (Patch){.x = x, .y = y, .edge = rail || x < TILE * 2u || y < TILE * 2u ||
                   image->width - x <= TILE * 3u || image->height - y <= TILE * 3u,
        .region = {.x = (uint8_t)x, .y = (uint8_t)y, .width = (uint8_t)w, .height = (uint8_t)h}};
    unsigned trim = count / 8u, keep = count - 2u * trim;
    for (unsigned c = 0; c < 3; ++c) {
        sort(sorted[c], count);
        unsigned range = sorted[c][count - trim - 1u] - sorted[c][trim];
        if (range > (rail ? 11u : MAX_SPREAD)) return false;
        if (range > patch->spread) patch->spread = range;
        centers[c] = sorted[c][count / 2u];
    }
    /* Reject the farthest RGB triplets as a unit. All three channel means are
     * then measured at the same coordinates, excluding dust and perforations. */
    unsigned order[TILE * TILE], cost[TILE * TILE];
    for (unsigned i = 0; i < count; ++i) {
        cost[i] = distance(samples[i][0], centers[0]) + distance(samples[i][1], centers[1]) +
                  distance(samples[i][2], centers[2]);
        unsigned at = i;
        while (at && cost[order[at - 1u]] > cost[i]) {
            order[at] = order[at - 1u];
            --at;
        }
        order[at] = i;
    }
    for (unsigned i = 0; i < keep; ++i) {
        const uint8_t *p = samples[order[i]];
        unsigned offset = (unsigned)(p - image->rgb) / 3u;
        unsigned bit = (offset / image->width - y) * w + offset % image->width - x;
        patch->region.retained |= UINT64_C(1) << bit;
        for (unsigned c = 0; c < 3; ++c) patch->linear[c] += linear_code[p[c]];
    }
    for (unsigned c = 0; c < 3; ++c) {
        patch->linear[c] = (patch->linear[c] + keep / 2u) / keep;
        patch->region.rgb[c] = (uint8_t)(patch->code[c] = to_code(patch->linear[c]));
    }
    patch->region.pixels = (uint8_t)keep;
    unsigned r = patch->code[0], g = patch->code[1], b = patch->code[2];
    if (r < 55u || r < g + 6u || g < b + 4u) return false;
    patch->score = r + 2u * g + b;
    return true;
}

static bool same_base(const Patch *a, const Patch *b, unsigned tolerance)
{
    return distance(a->code[0], b->code[0]) <= tolerance &&
           distance(a->code[1], b->code[1]) <= tolerance &&
           distance(a->code[2], b->code[2]) <= tolerance;
}

static void record(NegSample *result, const Patch *p, uint32_t sum[3])
{
    result->regions[result->patches++] = p->region;
    result->pixels += p->region.pixels;
    result->edge_patches += p->edge;
    if (p->spread > result->spread) result->spread = p->spread;
    for (unsigned c = 0; c < 3u; ++c) sum[c] += p->linear[c] * p->region.pixels;
}

static void mean_base(NegSample *result, const uint32_t sum[3])
{
    for (unsigned c = 0; c < 3; ++c) {
        result->base[c] = (uint8_t)to_code((sum[c] + result->pixels / 2u) / result->pixels);
    }
}

static const uint8_t *side_pixel(const NegPreview *im, unsigned side, unsigned a, unsigned d)
{
    unsigned x = side < 2u ? (side ? im->width - 1u - d : d) : a;
    unsigned y = side < 2u ? a : (side == 3u ? im->height - 1u - d : d);
    return im->rgb + 3u * (y * im->width + x);
}

static bool matches(const uint8_t *p, const uint8_t *q)
{
    return distance(p[0], q[0]) <= 12u && distance(p[1], q[1]) <= 12u &&
           distance(p[2], q[2]) <= 12u;
}

static bool opaque(const uint8_t *p)
{
    return p[0] < 50u && p[1] < 44u && p[2] < 38u;
}

static unsigned side_coverage(const NegPreview *im, unsigned side, unsigned depth,
                              const uint8_t base[3], bool dark)
{
    unsigned a = side < 2u ? im->height : im->width;
    unsigned hit = 0, n = 0;
    for (unsigned i = a / 7u; i < a - a / 7u; i += 2u) {
        const uint8_t *p = side_pixel(im, side, i, depth);
        hit += dark ? opaque(p) : matches(p, base);
        ++n;
    }
    return hit * 100u / n;
}

/* A rebate has support along a boundary and gives way to a distinct
 * image interior. Color alone cannot distinguish a subject from film base. */
static unsigned rebate_end(const NegPreview *im, unsigned side, unsigned depth,
                           const uint8_t base[3], unsigned support)
{
    unsigned cross = side < 2u ? im->width : im->height;
    if (side_coverage(im, side, depth, base, false) < support) return 0;
    unsigned limit = support < 50u ? support - 8u : 45u;
    for (unsigned d = depth + 1u; d + 5u < cross / 3u; ++d) {
        unsigned a = side_coverage(im, side, d, base, false);
        if (a > limit) continue;
        if (side_coverage(im, side, d + 2u, base, false) > limit ||
            side_coverage(im, side, d + 4u, base, false) > limit) return 0;
        return d;
    }
    return 0;
}

static unsigned carrier_end(const NegPreview *im, unsigned side)
{
    const uint8_t unused[3] = {0};
    unsigned cross = side < 2u ? im->width : im->height, carrier = 0;
    while (carrier < cross / 3u && side_coverage(im, side, carrier, unused, true) >= 72u)
        ++carrier;
    if (carrier < 2u || carrier == cross / 3u ||
        side_coverage(im, side, carrier + 2u, unused, true) >= 28u) return 0;
    return carrier;
}

static unsigned dense_scene_limit(const NegPreview *im)
{
    unsigned histogram[128] = {0}, total = 0;
    for (unsigned y = im->height / 8u; y < im->height - im->height / 8u; y += 2u) {
        for (unsigned x = im->width / 8u; x < im->width - im->width / 8u; x += 2u) {
            const uint8_t *p = im->rgb + 3u * (y * im->width + x);
            if (opaque(p) || light_hole(p) || p[0] >= 252u || p[1] >= 252u || p[2] >= 252u) continue;
            ++histogram[(p[0] + 2u * p[1] + p[2]) / 8u];
            ++total;
        }
    }
    unsigned count = 0;
    for (unsigned i = 128u; i; --i) {
        count += histogram[i - 1u];
        if (count * 100u >= total * 4u) return total ? (i - 1u) * 8u : 0;
    }
    return 0;
}

static void sample_rebates(const NegPreview *im, NegSample *result, unsigned scene_limit)
{
    unsigned best = 0;
    for (unsigned side = 0; side < 4u; ++side) {
        bool vert = side < 2u;
        unsigned along = vert ? im->height : im->width, cross = vert ? im->width : im->height;
        unsigned carrier = carrier_end(im, side);
        for (unsigned d = carrier; d + 1u < carrier + cross / 7u; ++d) {
            unsigned offset = side & 1u ? cross - d - 2u : d;
            Patch patches[NEG_PREVIEW_MAX_W / 8u];
            unsigned count = 0;
            for (unsigned a = 0; a + 8u <= along; a += 8u) {
                if (inspect(im, vert ? offset : a, vert ? a : offset, vert ? 2u : 8u,
                            vert ? 8u : 2u, true, &patches[count])) ++count;
            }
            if (count < MIN_TILES) continue;
            for (unsigned i = 0; i < count; ++i) {
                const Patch *anchor = &patches[i];
                if (anchor->score + 40u < scene_limit) continue;
                unsigned n = 0, lo = along, hi = 0;
                for (unsigned j = 0; j < count; ++j) {
                    const Patch *p = &patches[j];
                    if (!same_base(anchor, p, 7u)) continue;
                    unsigned a = vert ? p->y : p->x;
                    if (a < lo) lo = a;
                    if (a > hi) hi = a;
                    ++n;
                }
                if (n < MIN_TILES || n * 8u * 100u < along * 36u || hi - lo + 8u < along / 2u)
                    continue;
                unsigned metric = 12u * n + anchor->score / 3u;
                if (metric <= best) continue;
                unsigned end = rebate_end(im, side, d, anchor->region.rgb, 57u);
                if (!end || end > carrier + cross / 5u) continue;
                best = metric;
                result->rebate = true;
                result->patches = result->pixels = result->edge_patches = result->spread = 0;
                result->x = anchor->x;
                result->y = anchor->y;
                uint32_t sum[3] = {0};
                for (unsigned j = 0; j < count; ++j)
                    if (same_base(anchor, &patches[j], 7u)) record(result, &patches[j], sum);
                mean_base(result, sum);
            }
        }
    }
}

static void set_edge(NegRect *rect, const NegPreview *im, unsigned side, unsigned depth)
{
    switch (side) {
    case 0: rect->left = depth; break;
    case 1: rect->right = im->width - depth; break;
    case 2: rect->top = depth; break;
    default: rect->bottom = im->height - depth; break;
    }
}

static unsigned repeat_holes(const NegPreview *image, bool vertical, unsigned cross);

static void crop_bounds(const NegPreview *im, NegSample *result)
{
    result->picture = result->strip = (NegRect){0, 0, im->width, im->height};
    for (unsigned side = 0; side < 4u; ++side) {
        unsigned cross = side < 2u ? im->width : im->height;
        unsigned carrier = carrier_end(im, side), picture = 0;
        if (result->rail || result->rebate) {
            unsigned rail_end = 0;
            for (unsigned d = carrier; d < cross / 5u; ++d) {
                unsigned c = side & 1u ? cross - 1u - d : d;
                if (repeat_holes(im, side < 2u, c) >= 3u) rail_end = d + 1u;
            }
            unsigned start = rail_end ? rail_end - 1u : carrier;
            unsigned stop = rail_end ? start + cross / 9u + 2u : carrier + cross / 7u;
            for (unsigned d = start; d < stop && d + 5u < cross / 3u; ++d) {
                unsigned coverage = side_coverage(im, side, d, result->base, false);
                unsigned end = rebate_end(im, side, d, result->base, rail_end ? 32u : 57u);
                if (end && (rail_end || coverage >= 65u || end - d >= 2u)) {
                    picture = end;
                    break;
                }
            }
        }
        set_edge(&result->strip, im, side, carrier);
        set_edge(&result->picture, im, side, picture ? picture : carrier);
        result->crop_edges += picture != 0u || carrier != 0u;
    }
}

static unsigned repeat_holes(const NegPreview *image, bool vertical, unsigned cross)
{
    unsigned along = vertical ? image->height : image->width;
    unsigned first = 0, previous = 0, gap = 0, streak = 0, best = 0;
    bool in_run = false;
    for (unsigned i = 0; i <= along; ++i) {
        unsigned x = vertical ? cross : i, y = vertical ? i : cross;
        bool bright = i < along && light_hole(image->rgb + 3u * (y * image->width + x));
        if (bright && !in_run) {
            first = i;
            in_run = true;
        }
        if (!bright && in_run) {
            in_run = false;
            unsigned width = i - first;
            if (width < 2u || width > along / 8u) continue;
            unsigned center = first + width / 2u, step = center - previous;
            if (!streak || step < 4u || step > along / 4u) {
                streak = 1u;
                gap = 0;
            } else if (!gap || distance(step, gap) * 3u <= gap) {
                ++streak;
                gap = step;
            } else {
                streak = 2u;
                gap = step;
            }
            if (streak > best) best = streak;
            previous = center;
        }
    }
    return best;
}

/* The orange bridges between sprocket holes are unexposed film too. A
 * separately sampled bridge must support the adjacent stripe before we
 * trust it. The bridge locates the film and never enters the average. */
static bool corroborate(const NegPreview *image, const Patch *p, bool vertical,
                        unsigned cross, bool far_edge, const unsigned *holes,
                        unsigned first, unsigned last)
{
    unsigned start = vertical ? p->y : p->x;
    unsigned length = vertical ? p->region.height : p->region.width;
    for (unsigned d = first; d <= last; ++d) {
        if (holes[d] < 3u) continue;
        unsigned c = far_edge ? cross - 1u - d : d;
        unsigned matching = 0;
        for (unsigned a = start; a < start + length; ++a) {
            unsigned x = vertical ? c : a, y = vertical ? a : c;
            const uint8_t *rgb = image->rgb + 3u * (y * image->width + x);
            if (!light_hole(rgb) && distance(rgb[0], p->code[0]) <= 12u &&
                distance(rgb[1], p->code[1]) <= 13u && distance(rgb[2], p->code[2]) <= 16u) {
                if (++matching >= 2u) return true;
            }
        }
    }
    return false;
}

static void sample_rails(const NegPreview *image, NegSample *result)
{
    enum { ALONG = 8, ACROSS = 2, REPEAT = 3, MIN_WINDOWS = 4 };
    unsigned best = 0;
    for (unsigned axis = 0; axis < 2u; ++axis) {
        unsigned along = axis ? image->height : image->width;
        unsigned cross = axis ? image->width : image->height;
        unsigned depth = cross / 5u, max_gap = cross / 11u + 2u;
        unsigned grid_w = axis ? ACROSS : ALONG, grid_h = axis ? ALONG : ACROSS;
        for (unsigned side = 0; side < 2u; ++side) {
            unsigned holes[NEG_PREVIEW_MAX_H / 5u + 1u] = {0};
            for (unsigned d = 0; d < depth; ++d) {
                holes[d] = repeat_holes(image, axis != 0u, side ? cross - 1u - d : d);
                if (holes[d] >= REPEAT) result->perforated = true;
            }
            for (unsigned d = 2u; d + ACROSS <= depth; ++d) {
                unsigned repeats = 0;
                unsigned min = d > max_gap ? d - max_gap : 0u;
                for (unsigned k = min; k + 2u <= d; ++k) {
                    if (holes[k] > repeats) repeats = holes[k];
                }
                if (repeats < REPEAT) continue;
                unsigned offset = side ? cross - ACROSS - d : d;
                for (unsigned shift = 0; shift < ALONG; shift += ALONG / 2u) {
                    Patch patches[NEG_PREVIEW_MAX_W / ALONG];
                    unsigned count = 0;
                    for (unsigned a = shift; a + ALONG <= along; a += ALONG) {
                        Patch *p = &patches[count];
                        if (inspect(image, axis ? offset : a, axis ? a : offset,
                                    grid_w, grid_h, true, p) &&
                            corroborate(image, p, axis != 0u, cross, side != 0u, holes, min, d - 2u)) {
                            ++count;
                        }
                    }
                    for (unsigned i = 0; i < count; ++i) {
                        unsigned n = 0, score = 0, lo = along, hi = 0;
                        const Patch *anchor = &patches[i];
                        for (unsigned j = 0; j < count; ++j) {
                            const Patch *p = &patches[j];
                            if (!same_base(anchor, p, 7u)) continue;
                            unsigned a = axis ? p->y : p->x;
                            if (a < lo) lo = a;
                            if (a > hi) hi = a;
                            ++n;
                            score += p->score;
                        }
                        if (n < MIN_WINDOWS || hi - lo + ALONG < along / 4u) continue;
                        unsigned metric = score / n + 5u * n + 2u * repeats;
                        if (metric <= best) continue;
                        best = metric;
                        result->rail = true;
                        result->patches = result->pixels = result->edge_patches = result->spread = 0;
                        result->x = anchor->x;
                        result->y = anchor->y;
                        uint32_t sum[3] = {0};
                        for (unsigned j = 0; j < count; ++j) {
                            if (same_base(anchor, &patches[j], 7u)) record(result, &patches[j], sum);
                        }
                        mean_base(result, sum);
                    }
                }
            }
        }
    }
}

static uint16_t density_span(const NegPreview *image, const uint8_t base[3])
{
    unsigned hist[96] = {0}, count = 0;
    /* Trim the framing boundary. Ignore black carrier and clipped samples. */
    for (unsigned y = image->height / 8u; y < image->height - image->height / 8u; y += 2u) {
        for (unsigned x = image->width / 8u; x < image->width - image->width / 8u; x += 2u) {
            const uint8_t *p = image->rgb + 3u * (y * image->width + x);
            if (p[0] < 12u || p[1] < 12u || p[2] < 12u ||
                p[0] >= 252u || p[1] >= 252u || p[2] >= 252u) {
                continue;
            }
            int r = input_density[p[0]] - input_density[base[0]];
            int g = input_density[p[1]] - input_density[base[1]];
            int b = input_density[p[2]] - input_density[base[2]];
            if (r < -256 || g < -256 || b < -256) {
                continue;
            }
            /* A shared scale keeps a colored subject from setting three white points. */
            int d = (54 * r + 183 * g + 19 * b) / 256;
            unsigned bin = d > 0 ? (unsigned)d / 128u : 0u;
            ++hist[bin < 96u ? bin : 95u];
            ++count;
        }
    }
    if (count < 80u) {
        return 0;
    }
    unsigned quantile = (count * 97u + 99u) / 100u, seen = 0, bin = 0;
    for (; bin < 95u; ++bin) {
        seen += hist[bin];
        if (seen >= quantile) {
            break;
        }
    }
    unsigned span = 128u * (bin + 2u);
    return span < 1800u ? 0u : (uint16_t)span;
}

NegSample neg_sample(const NegPreview *image)
{
    NegSample result = {0};
    if (!image || image->width < 32u || image->height < 32u ||
        image->width > NEG_PREVIEW_MAX_W || image->height > NEG_PREVIEW_MAX_H) {
        return result;
    }
    result.quality = NEG_SAMPLE_NO_BASE;
    sample_rails(image, &result);
    unsigned scene_limit = result.rail ? 0 : dense_scene_limit(image);
    if (!result.rail) sample_rebates(image, &result, scene_limit);
    if (result.rail || result.rebate) {
        result.span_q12 = density_span(image, result.base);
        if (!result.span_q12) {
            if (!result.rail) {
                result = (NegSample){.quality = NEG_SAMPLE_NO_BASE, .perforated = result.perforated};
                crop_bounds(image, &result);
                return result;
            }
            result.span_q12 = 5325u;
        }
        neg_meter(image, result.base, &result.meter);
        result.quality = NEG_SAMPLE_STABLE;
        crop_bounds(image, &result);
        return result;
    }

    Patch candidates[MAX_CANDIDATES];
    unsigned count = 0;
    for (unsigned y = 0; y + TILE <= image->height; y += TILE) {
        for (unsigned x = 0; x + TILE <= image->width; x += TILE) {
            Patch patch;
            if (!inspect(image, x, y, TILE, TILE, false, &patch) || !patch.edge ||
                patch.score + 24u < scene_limit) {
                continue;
            }
            unsigned i = count;
            while (i && candidates[i - 1u].score < patch.score) {
                if (i < MAX_CANDIDATES) {
                    candidates[i] = candidates[i - 1u];
                }
                --i;
            }
            if (i < MAX_CANDIDATES) {
                candidates[i] = patch;
                count += count < MAX_CANDIDATES;
            }
        }
    }
    for (unsigned i = 0; i < count; ++i) {
        const Patch *anchor = &candidates[i];
        if (candidates[0].score - anchor->score > 32u) {
            break;
        }
        uint32_t sum[3] = {0};
        unsigned n = 0, edge = 0;
        unsigned minimum_x = image->width, maximum_x = 0, minimum_y = image->height, maximum_y = 0;
        for (unsigned j = 0; j < count; ++j) {
            const Patch *p = &candidates[j];
            if (!same_base(anchor, p, 5u)) {
                continue;
            }
            ++n;
            edge += p->edge;
            if (p->x < minimum_x) minimum_x = p->x;
            if (p->x > maximum_x) maximum_x = p->x;
            if (p->y < minimum_y) minimum_y = p->y;
            if (p->y > maximum_y) maximum_y = p->y;
        }
        if (n < MIN_TILES) {
            continue;
        }
        result.x = anchor->x;
        result.y = anchor->y;
        for (unsigned j = 0; j < count; ++j) {
            if (same_base(anchor, &candidates[j], 5u)) record(&result, &candidates[j], sum);
        }
        mean_base(&result, sum);
        result.span_q12 = density_span(image, result.base);
        if (result.span_q12) {
            neg_meter(image, result.base, &result.meter);
            bool widespread = maximum_x - minimum_x >= image->width / 4u ||
                              maximum_y - minimum_y >= image->height / 4u;
            result.quality = edge >= 4u && widespread ? NEG_SAMPLE_STABLE : NEG_SAMPLE_ESTIMATED;
        } else {
            result = (NegSample){.quality = NEG_SAMPLE_NO_BASE, .perforated = result.perforated};
        }
        crop_bounds(image, &result);
        return result;
    }
    crop_bounds(image, &result);
    return result;
}
