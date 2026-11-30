#include "negative.h"
#include "negative_tables.h"
#include "paper_tables.h"

enum {
    DEFAULT_SPAN = 5325,  /* 1.30 optical density in Q12. */
    MIN_REFERENCE_SPAN = 410,
    SCALE = 10000,
};

NegProfile neg_default(NegMode mode, unsigned roll)
{
    NegProfile profile = {.mode = (uint8_t)mode, .roll = (uint8_t)roll, .contrast = NEG_STANDARD};
    if (mode == NEG_MONO) {
        profile.base[0] = profile.base[1] = profile.base[2] = 234;
    } else {
        /* A starting estimate for an orange mask, replace with a roll sample. */
        profile.base[0] = 232;
        profile.base[1] = 182;
        profile.base[2] = 126;
    }
    return profile;
}

static bool separator(char c)
{
    return c == ' ' || c == ',' || c == '\t';
}

bool neg_parse_rgb(const char *text, uint8_t values[3], bool allow_unset)
{
    uint8_t parsed[3];
    while (*text == ' ' || *text == '\t') {
        ++text;
    }
    for (unsigned c = 0; c < 3; ++c) {
        if (*text < '0' || *text > '9') {
            return false;
        }
        unsigned n = 0, digits = 0;
        while (*text >= '0' && *text <= '9') {
            n = n * 10u + (unsigned)(*text++ - '0');
            if (++digits > 3u || n > 254u) {
                return false;
            }
        }
        parsed[c] = (uint8_t)n;
        if (c < 2u) {
            if (!separator(*text)) {
                return false;
            }
            while (separator(*text)) {
                ++text;
            }
        }
    }
    while (*text == ' ' || *text == '\t') {
        ++text;
    }
    if (*text || ((!parsed[0] || !parsed[1] || !parsed[2]) &&
                  !(allow_unset && !parsed[0] && !parsed[1] && !parsed[2]))) {
        return false;
    }
    for (unsigned c = 0; c < 3; ++c) {
        values[c] = parsed[c];
    }
    return true;
}

static char *decimal(char *out, unsigned value)
{
    if (value >= 100u) {
        *out++ = (char)('0' + value / 100u);
    }
    if (value >= 10u) {
        *out++ = (char)('0' + (value / 10u) % 10u);
    }
    *out++ = (char)('0' + value % 10u);
    return out;
}

void neg_format_rgb(const uint8_t values[3], char text[12])
{
    char *out = text;
    for (unsigned c = 0; c < 3; ++c) {
        out = decimal(out, values[c]);
        if (c < 2u) {
            *out++ = ',';
        }
    }
    *out = '\0';
}

static int32_t grayscale_density(const int32_t density[3])
{
    /* Green has the most weight. Applying the curve afterward keeps gray neutral. */
    return (54 * density[0] + 183 * density[1] + 19 * density[2]) / 256;
}

/* NegPy 0.71.1 neutral paper path adapted to fixed point. A measured film
 * base fixes the thin edge, and we explicitly pin it to display black. */
enum { Q = METER_ONE };
static int32_t clip(int32_t x, int32_t lo, int32_t hi)
{
    return x < lo ? lo : x > hi ? hi : x;
}

static int32_t mixq(int32_t a, int32_t b, int32_t fraction)
{
    return a + (b - a) * fraction / Q;
}

static int32_t paper_line(const NegCube *c, int32_t density)
{
    return PAPER_PIVOT + c->slope * (c->anchor - density) / Q;
}

static int32_t sigmoid(int32_t x)
{
    unsigned v = (unsigned)clip(x + 8 * Q, 0, 16 * Q - 1);
    unsigned i = v / 64u, f = v % 64u;
    return (int32_t)((paper_sigmoid[i] * (64u - f) + paper_sigmoid[i + 1u] * f + 32u) / 64u);
}

static int32_t midtone(int32_t value)
{
    /* tanh(x) = 2*sigmoid(2*x)-1. 0.05 * 0.6 is 123 in Q12. */
    int32_t wave = 2 * sigmoid((value - PAPER_PIVOT) * 10 / 3) - Q;
    return value + wave * 123 / Q;
}

static int32_t reflectance(const NegCube *c, int32_t value)
{
    value = midtone(value);
    int32_t sh = sigmoid(4 * (value - 6144));
    int32_t hi = Q - sigmoid(4 * (value - 1434));
    value += (c->shadow * sh + c->highlight * hi) / Q;
    unsigned x = (unsigned)clip(value + 5 * Q, 0, 8 * Q - 1);
    unsigned i = x / 32u, f = x % 32u;
    int32_t neutral = (int32_t)((paper_neutral[i] * (32u - f) + paper_neutral[i + 1u] * f + 16u) / 32u);
    int32_t hard = (int32_t)((paper_hard[i] * (32u - f) + paper_hard[i + 1u] * f + 16u) / 32u);
    return mixq(neutral, hard, (c->slope - 2 * Q) / 8);
}

/* Fit red and blue to green at the measured shadow and midtone. Where
 * there's a highlight reference, add the quadratic through that point.
 * Coefficients are stored in factored form, with the same two base anchors. */
static void prepare_cast(NegCube *c, const NegMeter *m)
{
    for (unsigned ch = 0; ch < 3u; ++ch) {
        c->cast_a[ch] = Q;
        c->cast_b[ch] = c->cast_m[ch] = c->cast_s[ch] = 0;
    }
    if ((m->bands & 6u) != 6u || m->confidence < Q / 10) return;
    int32_t gmid = m->neutral[1][1], gsh = m->neutral[2][1], ghl = m->neutral[0][1];
    for (unsigned ch = 0; ch < 3u; ch += 2u) {
        int32_t u[3];
        for (unsigned k = 0; k < 3u; ++k) {
            int32_t g = m->neutral[k][1], delta = m->neutral[k][ch] - g;
            u[k] = g + clip(delta * (m->confidence / 2) / Q, -Q / 5, Q / 5);
        }
        int32_t dm = u[1] - u[2];
        if (dm < Q / 12) continue;
        int32_t a = clip((gmid - gsh) * Q / dm, Q / 2, 3 * Q / 2);
        c->cast_a[ch] = a;
        c->cast_m[ch] = u[1];
        c->cast_s[ch] = u[2];
        if ((m->bands & 1u) && u[0] - u[1] > Q / 12 && u[0] - u[2] > Q / 8) {
            int32_t target = ghl - gmid - a * (u[0] - u[1]) / Q;
            int32_t denom = (u[0] - u[1]) * (u[0] - u[2]) / Q;
            c->cast_b[ch] = clip(target * Q / denom, -a / 4, a / 4);
        }
    }
}

static int32_t cast_density(const NegCube *c, unsigned channel, int32_t d)
{
    d = clip(d, 0, 2 * Q);
    int32_t a = c->cast_a[channel], b = c->cast_b[channel];
    /* Remove the polynomial's constant at d=0 to keep sampled film black.
     * At the far vertex continue flat, preserving the monotone transfer. */
    int32_t linear = a - b * (c->cast_m[channel] + c->cast_s[channel]) / Q;
    if (b < 0) d = clip(d, 0, -linear * Q / (2 * b));
    return (linear * d + b * (d * d / Q)) / Q;
}

bool neg_cube_begin(NegCube *cube, const NegProfile *profile)
{
    if (profile->mode > NEG_COLOR || profile->contrast > NEG_HARD || profile->roll >= NEG_ROLLS)
        return false;
    const NegMeter *m = &profile->meter;
    bool metered = m->span[0] && m->span[1] && m->span[2] && m->texture;
    bool reference = profile->white[0] || profile->white[1] || profile->white[2];
    for (unsigned c = 0; c < 3u; ++c) {
        unsigned base = profile->base[c], white = profile->white[c];
        if (!base || base > 254u || (reference && (!white || white >= base))) return false;
        int32_t span = metered ? m->span[c] : profile->span_q12 ? profile->span_q12 :
                       reference ? input_density[white] - input_density[base] : DEFAULT_SPAN;
        if (span < MIN_REFERENCE_SPAN) return false;
        cube->density_span[c] = (uint16_t)span;
    }
    int32_t luma_span = (1218 * cube->density_span[0] + 2570 * cube->density_span[1] +
                         308 * cube->density_span[2]) / Q;
    int32_t texture = metered ? m->texture : luma_span;
    int32_t ratio = 3686 * Q / texture;
    int32_t factor = clip((3 * Q + 2 * ratio) / 5, 0, ratio * 6 / 5);
    int32_t range = luma_span * factor / Q * 85 / 100;
    static const int32_t grade[] = {140, 115, 95};
    int32_t normal = clip(range * 290 / 115, 2 * Q, 10 * Q);
    cube->anchor = metered ? m->anchor : 2212;
    int32_t sh = metered ? m->shadow : Q / 10;
    int32_t hi = metered ? m->highlight : Q;
    int32_t reach = cube->anchor - sh;
    if (reach > Q / 12)
        normal = clip((PAPER_REACH - PAPER_PIVOT) * Q / reach, normal, 10 * Q);
    cube->slope = clip(normal * 115 / grade[profile->contrast], 2 * Q, 10 * Q);

    int32_t dark = midtone(paper_line(cube, sh)), bright = midtone(paper_line(cube, hi));
    cube->shadow = -clip((dark - midtone(PAPER_REACH) - 614) * 2 / 5, 0, 1229);
    int32_t weight = Q - sigmoid(4 * (bright - 1434));
    cube->highlight = clip((PAPER_HOLD - bright) * Q / clip(weight, 1, Q), 0, Q / 2);
    for (unsigned c = 0; c < 3u; ++c) cube->black[c] = clip(reflectance(cube, paper_line(cube, 0)), PAPER_BLACK, 65534);
    prepare_cast(cube, m);

    /* Align the final grid entries to the measured film base. */
    const unsigned divisor = NEG_GRID - 1u;
    for (unsigned c = 0; c < 3u; ++c) {
        for (unsigned n = 0; n < NEG_GRID; ++n) {
            unsigned units = n * profile->base[c];
            unsigned i = units / divisor, frac = units % divisor;
            unsigned d = input_density[i] * (divisor - frac);
            if (frac) d += input_density[i + 1u] * frac;
            cube->node_log[c][n] = (uint16_t)((d + divisor / 2u) / divisor);
        }
    }
    cube->next = 0;
    cube->profile = *profile;
    return true;
}

static uint16_t print_code(const NegCube *cube, unsigned ch, int32_t density)
{
    int32_t light = reflectance(cube, paper_line(cube, cast_density(cube, ch, density)));
    unsigned black = (unsigned)cube->black[ch];
    if (light <= (int32_t)black || density <= 0) return 0;
    unsigned linear = ((unsigned)light - black) * 65535u / (65535u - black);
    unsigned index = linear / 64u, frac = linear % 64u;
    return (uint16_t)((srgb_encode[index] * (64u - frac) + srgb_encode[index + 1u] * frac + 32u) / 64u);
}

static void grade(const NegCube *cube, const uint16_t logged[3], uint16_t output[3])
{
    int32_t d[3];
    for (unsigned c = 0; c < 3u; ++c) {
        int32_t input = logged[c] - input_density[cube->profile.base[c]];
        d[c] = input * Q / cube->density_span[c];
    }
    if (cube->profile.mode == NEG_MONO) {
        output[0] = output[1] = output[2] = print_code(cube, 1, grayscale_density(d));
    } else {
        for (unsigned c = 0; c < 3u; ++c) output[c] = print_code(cube, c, d[c]);
    }
    const NegProfile *p = &cube->profile;
    if (!(p->exposure || p->warmth || p->tint || p->saturation)) return;
    int32_t y = (2126 * output[0] + 7152 * output[1] + 722 * output[2]) / SCALE;
    int32_t mid = y * (SCALE - y) / (SCALE / 4);
    const int32_t shift[3] = {65 * p->warmth + 29 * p->tint,
        -53 * p->tint, -72 * p->warmth + 29 * p->tint};
    for (unsigned c = 0; c < 3u; ++c) {
        int32_t v = output[c] + (output[c] - y) * p->saturation / 8;
        v += mid * (250 * p->exposure + shift[c]) / SCALE;
        output[c] = (uint16_t)clip(v, 0, SCALE);
    }
}

void neg_rgb(const NegCube *cube, const uint8_t input[3], uint16_t output[3])
{
    uint16_t logged[3] = {input_density[input[0]], input_density[input[1]], input_density[input[2]]};
    grade(cube, logged, output);
}

void neg_filename(const NegProfile *profile, char filename[21])
{
    static const char hex[] = "0123456789ABCDEF";
    uint32_t hash = UINT32_C(2166136261);
    const uint8_t values[] = {4u, profile->mode, profile->roll, profile->contrast,
        profile->base[0], profile->base[1], profile->base[2],
        profile->white[0], profile->white[1], profile->white[2],
        (uint8_t)profile->span_q12, (uint8_t)(profile->span_q12 >> 8)};
    for (unsigned i = 0; i < sizeof(values); ++i) {
        hash = (hash ^ values[i]) * UINT32_C(16777619);
    }
    if (profile->exposure || profile->warmth || profile->tint || profile->saturation) {
        const int8_t tuning[] = {profile->exposure, profile->warmth, profile->tint, profile->saturation};
        for (unsigned i = 0; i < sizeof(tuning); ++i)
            hash = (hash ^ (uint8_t)tuning[i]) * UINT32_C(16777619);
    }
    const NegMeter *m = &profile->meter;
    const uint16_t measured[] = {m->span[0], m->span[1], m->span[2], m->texture, m->anchor,
        m->shadow, m->highlight, m->confidence, m->bands, (uint16_t)m->neutral[0][0],
        (uint16_t)m->neutral[0][1], (uint16_t)m->neutral[0][2], (uint16_t)m->neutral[1][0],
        (uint16_t)m->neutral[1][1], (uint16_t)m->neutral[1][2], (uint16_t)m->neutral[2][0],
        (uint16_t)m->neutral[2][1], (uint16_t)m->neutral[2][2]};
    for (unsigned i = 0; i < sizeof(measured) / sizeof(measured[0]); ++i) {
        hash = (hash ^ (uint8_t)measured[i]) * UINT32_C(16777619);
        hash = (hash ^ (measured[i] >> 8)) * UINT32_C(16777619);
    }
    filename[0] = 'N';
    filename[1] = profile->mode == NEG_MONO ? 'B' : 'C';
    filename[2] = (char)('1' + profile->roll);
    filename[3] = '_';
    for (unsigned i = 0; i < 8; ++i) {
        filename[4u + i] = hex[(hash >> (28u - 4u * i)) & 15u];
    }
    const char extension[] = ".cube";
    for (unsigned i = 0; i < sizeof(extension); ++i) {
        filename[12u + i] = extension[i];
    }
}

static char *sample_text(char *out, uint16_t sample, char after)
{
    *out++ = sample == SCALE ? '1' : '0';
    *out++ = '.';
    unsigned remainder = sample % SCALE;
    for (unsigned place = 1000u; place; place /= 10u) {
        *out++ = (char)('0' + remainder / place);
        remainder %= place;
    }
    *out++ = after;
    return out;
}

uint32_t neg_cube_emit(NegCube *cube, char *out, uint32_t capacity)
{
    char *next = out;
    if (!cube->next) {
        static const char prefix[] = "# Negative Auto - NegPy neutral paper\n# BASE ";
        static const char white[] = " WHITE ";
        static const char ending[] = "\nLUT_3D_SIZE 33\n";
        char base[12], ref[12];
        neg_format_rgb(cube->profile.base, base);
        neg_format_rgb(cube->profile.white, ref);
        if (capacity < 160u) {
            return 0;
        }
        const char *pieces[] = {prefix, base, white, ref, " CONTRAST "};
        for (unsigned piece = 0; piece < sizeof(pieces) / sizeof(pieces[0]); ++piece) {
            const char *line = pieces[piece];
            while (*line) {
                *next++ = *line++;
            }
        }
        *next++ = (char)('0' + cube->profile.contrast);
        for (unsigned i = 0; i < sizeof(ending) - 1u; ++i) {
            *next++ = ending[i];
        }
        {
            const char domain[] = "DOMAIN_MAX ";
            for (unsigned i = 0; i < sizeof(domain) - 1u; ++i) *next++ = domain[i];
            for (unsigned c = 0; c < 3u; ++c) {
                unsigned code = (cube->profile.base[c] * SCALE + 127u) / 255u;
                next = sample_text(next, (uint16_t)code, c < 2u ? ' ' : '\n');
            }
        }
        ++cube->next;
    }
    while (cube->next <= NEG_NODES && capacity - (uint32_t)(next - out) >= 21u) {
        unsigned n = cube->next++ - 1u;
        uint16_t logged[3] = {cube->node_log[0][n % NEG_GRID], cube->node_log[1][(n / NEG_GRID) % NEG_GRID],
                              cube->node_log[2][n / (NEG_GRID * NEG_GRID)]};
        uint16_t output[3];
        grade(cube, logged, output);
        for (unsigned c = 0; c < 3; ++c) {
            next = sample_text(next, output[c], c < 2u ? ' ' : '\n');
        }
    }
    return (uint32_t)(next - out);
}
