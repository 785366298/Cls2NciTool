#ifndef ARC_DECIMAL_H
#define ARC_DECIMAL_H

/* Internal arithmetic for the freestanding core. number() admits at most
   323 fractional digits. Coordinates and radii here have at most 7 whole
   digits. Store them as integers in 10^-324 mm, so even squared distances
   multiplied by 10000 have fewer than 668 digits. The angle calculation
   below needs at most 73 more digits on a single (unsquared) coordinate.
   No unbounded allocation, locale conversion or floating point subtraction
   of absolute coordinates. */
#include <stdint.h>
#include "cls2nci_core.h"

enum { RADIX = 1000000000, MM_WORDS = 36, ANGLE_WORDS = 8, DEC_WORDS = 76 };
typedef struct {
    int sign, n;
    uint32_t word[DEC_WORDS];  /* least significant first */
} Dec;

static void trim_dec(Dec *a) {
    while (a->n && !a->word[a->n - 1]) --a->n;
    if (!a->n) a->sign = 0;
}

static Dec dec_int(int64_t v, int shift) {
    Dec a = {0};
    if (!v) return a;
    a.sign = v < 0 ? -1 : 1;
    if (v < 0) v = -v;
    a.n = shift;
    while (v) {
        a.word[a.n++] = (uint32_t)(v % RADIX);
        v /= RADIX;
    }
    return a;
}

static Dec dec_grid(int64_t units4) {
    return dec_int(units4 * 100000, MM_WORDS - 1);
}

/* Only called with validated canonical decimals fitting the scale. */
static Dec dec_text(const char *s, int scale) {
    Dec a = {0};
    a.sign = *s == '-' ? -1 : 1;
    if (a.sign < 0) ++s;
    uint32_t whole = 0;
    while (*s && *s != '.') whole = whole * 10 + (*s++ - '0');
    a.n = scale + 1;
    a.word[scale] = whole;
    if (*s) ++s;
    while (*s) {
        uint32_t group = 0;
        for (int j = 0; j < 9; ++j) group = group * 10 + (*s ? *s++ - '0' : 0);
        a.word[--scale] = group;
    }
    trim_dec(&a);
    return a;
}

static int magnitude_cmp(const Dec *a, const Dec *b) {
    if (a->n != b->n) return a->n < b->n ? -1 : 1;
    for (int i = a->n - 1; i >= 0; --i)
        if (a->word[i] != b->word[i]) return a->word[i] < b->word[i] ? -1 : 1;
    return 0;
}
static Dec dec_neg(Dec a) { a.sign = -a.sign; return a; }
static Dec dec_abs(Dec a) { if (a.sign < 0) a.sign = 1; return a; }

static Dec dec_add(Dec a, Dec b) {
    if (!a.sign) return b;
    if (!b.sign) return a;
    if (magnitude_cmp(&a, &b) < 0) { Dec tmp = a; a = b; b = tmp; }
    int carry = 0, sign = a.sign * b.sign;
    for (int i = 0; i < a.n; ++i) {
        int v = (int)a.word[i] + carry;
        if (i < b.n) v += sign * (int)b.word[i];
        carry = v >= RADIX ? 1 : v < 0 ? -1 : 0;
        a.word[i] = (uint32_t)(v - carry * RADIX);
    }
    if (carry) a.word[a.n++] = 1;
    trim_dec(&a);
    return a;
}
static Dec dec_sub(Dec a, Dec b) { return dec_add(a, dec_neg(b)); }

static Dec dec_mul(Dec a, Dec b) {
    Dec p = {0};
    if (!a.sign || !b.sign) return p;
    p.n = a.n + b.n;
    p.sign = a.sign * b.sign;
    for (int i = 0; i < a.n; ++i) {
        if (!a.word[i]) continue;
        uint64_t carry = 0;
        for (int j = 0; j < b.n; ++j) {
            uint64_t v = (uint64_t)a.word[i] * b.word[j] + p.word[i+j] + carry;
            p.word[i+j] = (uint32_t)(v % RADIX);
            carry = v / RADIX;
        }
        p.word[i+b.n] = (uint32_t)carry;
    }
    trim_dec(&p);
    return p;
}
static Dec dec_square(Dec a) { return dec_mul(a, a); }

static Dec dec_times(Dec a, unsigned m) {
    uint64_t carry = 0;
    for (int i = 0; i < a.n; ++i) {
        uint64_t v = (uint64_t)a.word[i] * m + carry;
        a.word[i] = (uint32_t)(v % RADIX);
        carry = v / RADIX;
    }
    if (carry) a.word[a.n++] = (uint32_t)carry;
    return a;
}
static Dec dec_div(Dec a, unsigned divisor) {
    uint64_t rem = 0;
    for (int i = a.n - 1; i >= 0; --i) {
        uint64_t v = rem * RADIX + a.word[i];
        a.word[i] = (uint32_t)(v / divisor);
        rem = v % divisor;
    }
    trim_dec(&a);
    return a;
}

/* Convert only the leading words of the final signed products, after
   all cancellation. Put both on the same scale even on platforms where
   long double has a limited exponent range. */
static long double product_value(const Dec *p, int scale) {
    if (!p->sign) return 0;
    int low = p->n > 3 ? p->n - 3 : 0;
    long double v = 0;
    for (int i = p->n - 1; i >= low; --i) v = v * RADIX + p->word[i];
    for (int i = low; i < scale; ++i) v /= RADIX;
    return p->sign * v;
}

typedef struct { int64_t x, y; } GridVector;
typedef struct { Dec x, y; } DecVector;
typedef struct { Dec cross, dot; } DecProducts;
typedef struct { Dec lower2, upper2; } RadiusBounds;

static DecVector local_xy(char point[][NCI_NUM_SIZE], const DecVector *center) {
    DecVector v;
    v.x = dec_sub(dec_text(point[0], MM_WORDS), center->x);
    v.y = dec_sub(dec_text(point[1], MM_WORDS), center->y);
    return v;
}
static DecProducts vector_products(const DecVector *a, const DecVector *b) {
    DecProducts p;
    p.cross = dec_sub(dec_mul(a->x, b->y), dec_mul(a->y, b->x));
    p.dot = dec_add(dec_mul(a->x, b->x), dec_mul(a->y, b->y));
    return p;
}
static DecProducts grid_products(GridVector a, GridVector b) {
    DecVector v = {dec_grid(a.x), dec_grid(a.y)}, u = {dec_grid(b.x), dec_grid(b.y)};
    return vector_products(&v, &u);
}
static RadiusBounds radius_bounds(const char *radius) {
    Dec r = dec_text(radius, MM_WORDS);
    Dec min = dec_grid(100), max = dec_grid(10000);
    /* Compare 100 times the lengths, keeping the 1% term integral. */
    Dec tolerance = magnitude_cmp(&r, &min) < 0 ? min : magnitude_cmp(&r, &max) > 0 ? max : r;
    Dec scaled = dec_times(r, 100);
    Dec lower = dec_sub(scaled, tolerance);
    RadiusBounds bounds = {0};
    if (lower.sign > 0) bounds.lower2 = dec_square(lower);
    bounds.upper2 = dec_square(dec_add(scaled, tolerance));
    return bounds;
}
static int inside_radius(Dec length2, const RadiusBounds *bounds) {
    Dec scaled = dec_times(length2, 10000);
    return length2.sign && magnitude_cmp(&scaled, &bounds->lower2) >= 0 &&
           magnitude_cmp(&scaled, &bounds->upper2) <= 0;
}
enum { RADIUS_OK, RADIUS_OUTSIDE, RADIUS_DISTORTED };
static int check_radius(const DecVector *v, GridVector printed, const RadiusBounds *bounds) {
    Dec src = dec_add(dec_square(v->x), dec_square(v->y));
    Dec out = dec_add(dec_square(dec_grid(printed.x)), dec_square(dec_grid(printed.y)));
    if (!inside_radius(src, bounds) || !inside_radius(out, bounds)) return RADIUS_OUTSIDE;
    /* |printed length - source length| <= source length / 2. This also
       rules out a direction inferred from a vector shorter than half a cell. */
    Dec four_out = dec_times(out, 4), nine_src = dec_times(src, 9);
    if (magnitude_cmp(&four_out, &src) < 0 || magnitude_cmp(&four_out, &nine_src) > 0)
        return RADIUS_DISTORTED;
    return RADIUS_OK;
}

/* For a split at 180 degrees and a remaining sweep of k * 45 degrees,
   the exact midpoint is (k * start + 4 * end) / (k + 4). The lowest
   retained decimal place is far below the fifth digit used for rounding. */
static int64_t decimal_rational_z(const char *start, const char *end, int k) {
    Dec a = dec_times(dec_text(start, MM_WORDS), k);
    Dec b = dec_times(dec_text(end, MM_WORDS), 4);
    Dec z = dec_div(dec_add(a, b), k + 4);
    int64_t rounded = (int64_t)z.word[MM_WORDS] * 10000 +
                      (z.word[MM_WORDS-1] + 50000) / 100000;
    return z.sign * rounded;
}

/* Slow path for the 1% sweep limit and half-grid Z rounding.
   Angles are fixed point with 72 decimal places. Reduce to atan(x) for
   0 <= x <= 1/2 before using the alternating series. */
static Dec decimal_pi(void) {
    return dec_text("3.141592653589793238462643383279502884197169399375105820974944592307816406",
                    ANGLE_WORDS);
}
static Dec angle_ratio(Dec a, Dec b) {
    Dec q = {0};
    q.n = ANGLE_WORDS;
    q.sign = 1;
    for (int i = ANGLE_WORDS - 1; i >= 0; --i) {
        for (int digit = 0; digit < 9; ++digit) {
            a = dec_times(a, 10);
            q.word[i] *= 10;
            while (magnitude_cmp(&a, &b) >= 0) {
                a = dec_sub(a, b);
                ++q.word[i];
            }
        }
    }
    trim_dec(&q);
    return q;
}
static Dec angle_mul(Dec a, Dec b) {
    Dec p = dec_mul(a, b), q = {0};
    if (p.n > ANGLE_WORDS) {
        q.sign = p.sign;
        q.n = p.n - ANGLE_WORDS;
        for (int i = 0; i < q.n; ++i) q.word[i] = p.word[i + ANGLE_WORDS];
    }
    return q;
}
/* At most 121 nonzero powers of x. Each power loses < 4 units
   (the previous error is multiplied by <= 1/4), each term < 1
   additional unit. Allow 10^-66 radians per angle including reduction. */
enum { ANGLE_ERROR = 1000000 };
static Dec precise_sweep(const DecProducts *products, int split, const Dec *pi) {
    Dec a = dec_abs(products->cross), b = dec_abs(products->dot);
    int swap = magnitude_cmp(&a, &b) > 0;
    if (swap) { Dec tmp = a; a = b; b = tmp; }
    Dec twice = dec_times(a, 2);
    int reduce = magnitude_cmp(&twice, &b) > 0;
    Dec x = reduce ? angle_ratio(dec_sub(b, a), dec_add(b, a)) : angle_ratio(a, b);
    Dec factor = dec_neg(angle_mul(x, x));
    Dec sum = x, power = x;
    for (unsigned odd = 3; power.sign; odd += 2) {
        power = angle_mul(power, factor);
        sum = dec_add(sum, dec_div(power, odd));
    }
    if (reduce) sum = dec_sub(dec_div(*pi, 4), sum);
    if (swap) sum = dec_sub(dec_div(*pi, 2), sum);
    /* Direction has been checked. Only a split starts at the antipode. */
    int obtuse = split ? products->dot.sign > 0 : products->dot.sign < 0;
    return obtuse ? dec_sub(*pi, sum) : sum;
}

/* Sign of 100 * |printed - source| - source. Each angle contributes
   at most 100 error units to the first term, source one more. */
static int compare_sweeps(const DecProducts *original, GridVector a, GridVector b, int split) {
    Dec pi = decimal_pi();
    DecProducts grid = grid_products(a, b);
    Dec source = precise_sweep(original, split, &pi);
    Dec printed = precise_sweep(&grid, split, &pi);
    Dec diff = dec_sub(dec_times(dec_abs(dec_sub(printed, source)), 100), source);
    Dec uncertainty = dec_int(201 * ANGLE_ERROR, 0);
    return magnitude_cmp(&diff, &uncertainty) <= 0 ? 0 : diff.sign;
}

/* Compare (Zs-B)*sweep + (Ze-B)*pi with zero, without dividing or
   subtracting rounded Z coordinates. B is the contested half-grid value. */
static int resolve_z(const char *start, const char *end, const DecProducts *p,
                     int64_t lower, int64_t *result) {
    Dec pi = decimal_pi();
    Dec sweep = precise_sweep(p, 1, &pi);
    Dec boundary = dec_int((2 * lower + 1) * 50000, MM_WORDS - 1);
    Dec a = dec_sub(dec_text(start, MM_WORDS), boundary);
    Dec b = dec_sub(dec_text(end, MM_WORDS), boundary);
    Dec diff = dec_add(dec_mul(a, sweep), dec_mul(b, pi));
    Dec uncertainty = dec_times(dec_add(dec_abs(a), dec_abs(b)), ANGLE_ERROR);
    if (magnitude_cmp(&diff, &uncertainty) <= 0) return 0;
    *result = lower + (diff.sign > 0);
    return 1;
}

#endif
