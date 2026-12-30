#include "cls2nci_core.h"
#include "arc_decimal.h"
#include <stdint.h>
#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

/* The core deliberately does not use locale-sensitive conversion functions.
   CLS files are byte records and the NCI template contains GBK bytes. */
typedef struct { const char *p; size_t n; } Span;
typedef struct { wchar_t *data; size_t capacity, used; } Text;

static void putw_char(Text *t, wchar_t c) {
    if (t->used + 1 < t->capacity) {
        t->data[t->used] = c;
        t->data[t->used + 1] = 0;
    }
    ++t->used;
}
static void wide(Text *t, const wchar_t *s) { while (*s) putw_char(t, *s++); }
static void narrow(Text *t, const char *s) {
    while (*s) putw_char(t, (unsigned char)*s++);
}
static void count(Text *t, size_t n) {
    if (n >= 10) count(t, n / 10);
    putw_char(t, (wchar_t)(L'0' + n % 10));
}
static int fail(NciError *e, size_t line, const wchar_t *why, Span record) {
    Text t = {e->message, NCI_ERROR_SIZE, 0};
    e->line = line;
    if (line) { wide(&t, L"第 "); count(&t, line); wide(&t, L" 行："); }
    wide(&t, why);
    if (record.n) {
        wide(&t, L" ");
        for (size_t i = 0; i < record.n && t.used + 1 < t.capacity; ++i) {
            unsigned char c = (unsigned char)record.p[i];
            putw_char(&t, c >= 32 && c < 127 ? (wchar_t)c : L'?');
        }
    }
    return 0;
}
#define ERROR_AT(e,l,m) fail((e), (l), (m), (Span){0})

static int blank(char c) { return c == ' ' || c == '\t' || c == '\v' || c == '\f'; }
static Span trim(Span s) {
    while (s.n && blank(*s.p)) { ++s.p; --s.n; }
    while (s.n && blank(s.p[s.n - 1])) --s.n;
    return s;
}
static Span take(Span *s, char separator) {
    size_t i = 0;
    while (i < s->n && s->p[i] != separator) ++i;
    Span result = {s->p, i};
    if (i == s->n) *s = (Span){0};
    else { s->p += i + 1; s->n -= i + 1; }
    return trim(result);
}
static int equal(Span s, const char *word) {
    return s.n == strlen(word) && !memcmp(s.p, word, s.n);
}
/* Only the record name is case-insensitive. Keep fields and diagnostics intact. */
static int record_is(Span name, const char *upper) {
    if (name.n != strlen(upper)) return 0;
    for (size_t i = 0; i < name.n; ++i) {
        char c = name.p[i];
        if (c >= 'a' && c <= 'z') c -= 'a' - 'A';
        if (c != upper[i]) return 0;
    }
    return 1;
}
static int digit(char c) { return c >= '0' && c <= '9'; }

/* Canonical decimal text. Trailing zeroes are discarded, but no rounding is
   done here. The output is bounded by NCI_NUM_SIZE and rejects infinities. */
static int number(Span input, char out[NCI_NUM_SIZE]) {
    char digits[NCI_NUM_SIZE];
    size_t n = 0, i = 0, point = 0;
    int negative;
    int64_t exponent = 0;
    input = trim(input);
    if (!input.n || input.n >= NCI_NUM_SIZE) return 0;
    negative = input.p[0] == '-';
    if (negative || input.p[0] == '+') ++i;
    if (i == input.n) return 0;
    int saw_point = 0, saw_digit = 0;
    for (; i < input.n; ++i) {
        char c = input.p[i];
        if (c == '.' && !saw_point) { saw_point = 1; point = n; continue; }
        if (!digit(c)) break;
        if (n + 1 >= sizeof digits) return 0;
        digits[n++] = c;
        saw_digit = 1;
    }
    if (!saw_digit) return 0;
    if (!saw_point) point = n;
    if (i < input.n && (input.p[i] == 'e' || input.p[i] == 'E')) {
        int minus = 0;
        ++i;
        if (i < input.n && (input.p[i] == '+' || input.p[i] == '-')) {
            minus = input.p[i] == '-'; ++i;
        }
        if (i == input.n || !digit(input.p[i])) return 0;
        for (; i < input.n && digit(input.p[i]); ++i) {
            if (exponent > 1000000) return 0;
            exponent = exponent * 10 + input.p[i] - '0';
        }
        if (minus) exponent = -exponent;
    }
    if (i != input.n) return 0;
    int64_t decimal = (int64_t)point + exponent;
    size_t first = 0, last = n;
    while (first < n && digits[first] == '0') ++first;
    if (first == n) { strcpy(out, "0"); return 1; }
    while (last > first + 1 && digits[last - 1] == '0') --last;
    if (decimal - (int64_t)first > 309 || (int64_t)last - decimal >= 9 * MM_WORDS)
        return 0;
    char *p = out;
    if (negative) *p++ = '-';
    if (decimal <= (int64_t)first) {
        *p++ = '0'; *p++ = '.';
        int64_t zeros = (int64_t)first - decimal;
        if (zeros < 0 || zeros > (int64_t)NCI_NUM_SIZE - 4) return 0;
        while (zeros-- > 0) *p++ = '0';
        for (size_t k = first; k < last; ++k) *p++ = digits[k];
    } else if (decimal >= (int64_t)last) {
        for (size_t k = first; k < last; ++k) *p++ = digits[k];
        int64_t zeros = decimal - (int64_t)last;
        if (zeros < 0 || zeros > (int64_t)NCI_NUM_SIZE - 4) return 0;
        while (zeros-- > 0) *p++ = '0';
    } else {
        for (size_t k = first; k < (size_t)decimal; ++k) *p++ = digits[k];
        *p++ = '.';
        for (size_t k = (size_t)decimal; k < last; ++k) *p++ = digits[k];
    }
    *p = 0;
    return 1;
}
static int positive(const char *s) { return s[0] != '-' && strcmp(s, "0") != 0; }

/* Compare the magnitude of a canonical decimal to a positive integer limit. */
static int within(const char *s, const char *limit) {
    if (*s == '-') ++s;
    const char *dot = strchr(s, '.');
    size_t digits = dot ? (size_t)(dot - s) : strlen(s);
    return digits < strlen(limit) || (digits == strlen(limit) && strcmp(s, limit) <= 0);
}

/* Round a canonical decimal to at most four places, half away from zero. */
static void measure(char *s) {
    char *dot = s;
    while (*dot && *dot != '.') ++dot;
    if (!*dot) { size_t n = strlen(s); s[n] = '.'; s[n + 1] = 0; return; }
    if (strlen(dot + 1) > 4) {
        int carry = dot[5] >= '5';
        char *end = dot + 5;
        *end = 0;
        char *start = s + (*s == '-');
        for (char *q = end; carry && q > start;) {
            --q;
            if (*q == '.') continue;
            if (*q == '9') *q = '0';
            else { ++*q; carry = 0; }
        }
        if (carry) {
            size_t old = strlen(s);
            for (size_t k = old + 1; k > (size_t)(start - s); --k) s[k] = s[k - 1];
            *start = '1';
            dot = s + (dot - s) + 1;
            end = s + (end - s) + 1;
        }
        while (end > dot + 1 && end[-1] == '0') --end;
        *end = 0;
    }
    dot = s;
    while (*dot && *dot != '.') ++dot;
    if (*dot) {
        char *end = s + strlen(s);
        while (end > dot + 1 && end[-1] == '0') --end;
        *end = 0;
    }
    if (!strcmp(s, "-0.") || !strcmp(s, "-0")) strcpy(s, "0.");
    else if (!strchr(s, '.')) { size_t n = strlen(s); s[n] = '.'; s[n + 1] = 0; }
}
static void rpm_format(char *s) {
    char *dot = strchr(s, '.');
    if (dot) {
        char *end = s + strlen(s);
        while (end > dot + 1 && end[-1] == '0') --end;
        if (end == dot + 1) --end;
        *end = 0;
    }
    if (!strcmp(s, "-0")) strcpy(s, "0");
}

/* Units of 0.0001 for bounded numbers. Truncates any extra places. */
static int64_t units(const char *s) {
    int sign = *s == '-' ? -1 : 1;
    if (sign < 0) ++s;
    int64_t v = 0;
    while (*s && *s != '.') v = v * 10 + (*s++ - '0');
    if (*s) ++s;
    for (int i = 0; i < 4; ++i) v = v * 10 + (*s ? *s++ - '0' : 0);
    return sign * v;
}
static int parameter(Span input, char out[NCI_NUM_SIZE], const char *limit) {
    /* Check the unrounded decimal, including values just below one unit. */
    return number(input, out) && within(out, limit) && units(out) > 0;
}
static int on_grid(const char *canonical) {
    const char *dot = strchr(canonical, '.');
    return !dot || strlen(dot + 1) <= 4;
}
static void format_units(char *s, int64_t n) {
    if (n < 0) { *s++ = '-'; n = -n; }
    int64_t whole = n / 10000;
    char digits[24]; size_t used = 0;
    do { digits[used++] = (char)('0' + whole % 10); whole /= 10; } while (whole);
    while (used) *s++ = digits[--used];
    *s++ = '.';
    int fraction = (int)(n % 10000);
    for (int scale = 1000; fraction; scale /= 10) {
        *s++ = (char)('0' + fraction / scale);
        fraction %= scale;
    }
    *s = 0;
}

/* Approximation only for the Z rounding filter. */
static long double decimal_value(const char *s) {
    int negative = *s == '-';
    if (negative || *s == '+') ++s;
    long double value = 0, place = 1;
    while (*s && *s != '.') value = value * 10 + (*s++ - '0');
    if (*s) ++s;
    while (*s) { place /= 10; value += (*s++ - '0') * place; }
    return negative ? -value : value;
}
static long double absolute(long double x) { return x < 0 ? -x : x; }
/* Canonical decimals have no leading or trailing zeroes. Only one-digit
   integer parts can fit either interval, so lexical order here is numeric. */
static int component_ok(const char *s, int unit, int allow_negative_unit) {
    if (*s == '-') {
        if (unit && !allow_negative_unit) return 0;
        ++s;
    }
    if (s[1] && s[1] != '.') return 0;
    if (!unit) return strcmp(s, "0.000001") <= 0;
    return strcmp(s, "0.999999") >= 0 && strcmp(s, "1.000001") <= 0;
}

static int append(NciBuffer *b, size_t *capacity, const char *s) {
    size_t n = strlen(s);
    if (n > SIZE_MAX - b->size - 1) return 0;
    size_t need = b->size + n + 1;
    if (need > *capacity) {
        size_t cap = *capacity ? *capacity : 1024;
        while (cap < need) cap = cap > SIZE_MAX / 2 ? need : cap * 2;
        char *p = realloc(b->data, cap);
        if (!p) return 0;
        b->data = p; *capacity = cap;
    }
    memcpy(b->data + b->size, s, n);
    b->size += n;
    b->data[b->size] = 0;
    return 1;
}
static int emit(NciBuffer *b, size_t *capacity, const char *const parts[]) {
    for (size_t i = 0; parts[i]; ++i)
        if (!append(b, capacity, parts[i])) return 0;
    return 1;
}

/* Open addressing on feed in 0.0001 mm/min units. Zero is never a valid feed.
   first records insertion order so a later tie still picks the earliest feed. */
typedef struct { uint32_t key; size_t count, first; } FeedEntry;
typedef struct {
    FeedEntry *entries, best;
    size_t used, capacity;
    uint32_t min, max;
} FeedStats;

static FeedEntry *feed_slot(FeedEntry *table, size_t capacity, uint32_t key) {
    uint32_t hash = key * UINT32_C(2654435761);
    size_t i = (hash ^ (hash >> 16)) & (capacity - 1);
    while (table[i].key && table[i].key != key) i = (i + 1) & (capacity - 1);
    return table + i;
}
static int record_feed(FeedStats *stats, uint32_t key) {
    if (stats->used >= stats->capacity / 2) {
        size_t cap = stats->capacity ? stats->capacity * 2 : 16;
        if (cap < stats->capacity || cap > SIZE_MAX / sizeof(FeedEntry)) return 0;
        FeedEntry *entries = malloc(cap * sizeof *entries);
        if (!entries) return 0;
        memset(entries, 0, cap * sizeof *entries);
        for (size_t i = 0; i < stats->capacity; ++i) {
            FeedEntry old = stats->entries[i];
            if (old.key) *feed_slot(entries, cap, old.key) = old;
        }
        free(stats->entries);
        stats->entries = entries; stats->capacity = cap;
    }
    FeedEntry *entry = feed_slot(stats->entries, stats->capacity, key);
    if (!entry->key) {
        entry->key = key;
        entry->first = stats->used++;
        if (!stats->min || key < stats->min) stats->min = key;
        if (key > stats->max) stats->max = key;
    }
    ++entry->count;
    if (entry->count > stats->best.count ||
        (entry->count == stats->best.count && entry->first < stats->best.first))
        stats->best = *entry;
    return 1;
}

typedef struct {
    NciBuffer bytes;
    size_t capacity;
    char previous[3][NCI_NUM_SIZE], first[3][NCI_NUM_SIZE];
    char raw_previous[3][NCI_NUM_SIZE];
    char raw_center[2][NCI_NUM_SIZE], radius[NCI_NUM_SIZE];
    char feed[NCI_NUM_SIZE];
    char tool[12], diameter[NCI_NUM_SIZE], rpm[NCI_NUM_SIZE];
    char corner[NCI_NUM_SIZE], length[NCI_NUM_SIZE];
    int corner_clamped, last_rapid;
    FeedStats down, up;
    int pending_rapid;         /* Independent of the current modal feed. */
    int has_move, load_seen, seen_msys, named;
    size_t rapid_count, linear_count, arc_count;
    int pending_circle, center_on_grid;
    size_t circle_line;
    char center[3][NCI_NUM_SIZE];
    int direction;  /* -1 clockwise, +1 counter-clockwise */
} Operation;

typedef struct {
    Operation *ops;
    size_t op_count, op_capacity;
    enum { BEFORE_PATH, LEADING_MSYS, IN_PATH, AFTER_PATH } state;
    int writing;
    NciOptions options;
    char output_feed[NCI_NUM_SIZE], output_rpm[NCI_NUM_SIZE], output_diameter[NCI_NUM_SIZE];
    char output_tool[NCI_NUM_SIZE];
    char tool_text[NCI_NUM_SIZE]; /* Current LOAD persists across operations. */
    NciReport *report;
    NciError *error;
    FeedStats feeds;
} Work;

static Operation *current(Work *w) { return w->state == IN_PATH ? &w->ops[w->op_count - 1] : NULL; }
static int new_operation(Work *w) {
    if (w->op_count == w->op_capacity) {
        size_t cap = w->op_capacity ? w->op_capacity * 2 : 4;
        if (cap < w->op_capacity || cap > SIZE_MAX / sizeof(*w->ops)) return 0;
        Operation *p = realloc(w->ops, cap * sizeof(*p));
        if (!p) return 0;
        w->ops = p; w->op_capacity = cap;
    }
    Operation *op = &w->ops[w->op_count];
    memset(op, 0, sizeof *op);
    strcpy(op->corner, "0.2");
    strcpy(op->length, "75.");
    op->seen_msys = w->state == LEADING_MSYS;
    ++w->op_count;
    w->state = IN_PATH;
    return 1;
}
static int ensure_operation(Work *w) { return w->state == IN_PATH || new_operation(w); }

static int axis(Span fields) {
    char value[NCI_NUM_SIZE];
    for (int i = 0; i < 3; ++i)
        if (!number(take(&fields, ','), value) || !component_ok(value, i == 2, 0))
            return 0;
    return !fields.p;
}
static int parse_goto(Span fields, char xyz[3][NCI_NUM_SIZE], char raw[3][NCI_NUM_SIZE]) {
    for (int i = 0; i < 3; ++i) {
        if (!number(take(&fields, ','), xyz[i])) return 0;
        if (!within(xyz[i], "1000000")) return 3;
        strcpy(raw[i], xyz[i]);
        measure(xyz[i]);
    }
    if (fields.p) {
        Span copy = fields; size_t count_fields = 1;
        for (size_t i = 0; i < copy.n; ++i) if (copy.p[i] == ',') ++count_fields;
        if (!axis(fields)) return count_fields == 3 ? 2 : 0;
    }
    return 1;
}
static int parse_tool_number(Span field, char text[NCI_NUM_SIZE]) {
    /* number() expands exponents and strips redundant zeros. Only compare
       canonical digits, even for integers hundreds of digits long. */
    return number(field, text) && positive(text) && !strchr(text, '.') &&
           within(text, "2147483647");
}

static const char *header_diameter(const Operation *op, const Work *w) {
    return w->report->multiple_diameters && *op->diameter ? op->diameter : w->output_diameter;
}
static const char *header_rpm(const Operation *op, const Work *w) {
    return w->report->multiple_rpms && *op->rpm ? op->rpm : w->output_rpm;
}

/* The first header also depends on later operations. Only assemble complete
   headers after the entire input has passed validation. */
static int write_header(Operation *op, Work *w) {
    const char *diameter = header_diameter(op, w), *rpm = header_rpm(op, w);
    const char *tool = w->options.override_tool ? w->output_tool : op->tool;
    int64_t max_corner = units(diameter) / 2;
    if (units(op->corner) > max_corner) {
        format_units(op->corner, max_corner);
        op->corner_clamped = w->report->corner_clamped = 1;
    }
    char down[24], up[24];
    format_units(down, op->down.best.key ? op->down.best.key : units(w->output_feed));
    format_units(up, op->up.best.key ? op->up.best.key : units(w->output_feed));
    const char *parts[] = {
        "1050\r\n9 34 0 0 0 0 0 0 T\r\n"
        "1011\r\n0. 0. 0. 0. 0. 0. 0. 0. 0. 0.\r\n"
        "1012\r\n2 0 0 0 0 0 0 0 0 0\r\n"
        "1013\r\n0 ", diameter, " ", op->corner, " 1 1 0. 0. 0. 2 C:\\MCAM9\\MILL\\TOOLS\\FLATMILL.MC9\r\n"
        "1014\r\n1. 0. 0. 0. 1. 0. 0. 0. 1.\r\n"
        "1016\r\n2 19 1 1 0. 0. 0. 41 0 1 2 0 0. -1 1 2 2\r\n"
        "1017\r\n1. 0. 0. 0. 1. 0. 0. 0. 1.\r\n"
        "1025\r\n0 0 0 0 0 0 0 0 0 0\r\n"
        "1027\r\n1. 0. 0. 0. 1. 0. 0. 0. 1. 0. 0. 0.\r\n"
        "1028\r\n0 0 0. 0. 1. 0. 0. 1. 0 0 0 0\r\n"
        "1029\r\n0. 0. 0. 0. 0. 0. 0. 0. 0. 0 0\r\n"
        "1020\r\n0. 0. 0. 0. 0. 0. 0 0. 0. 0. 0. 0 10000 NONE\r\n"
        "20001\r\n\xb4\xd6\xc6\xa4\xb5\xb6\r\n20002\r\n\r\n20003\r\n\r\n"
        "20004\r\n", tool, " 19 5 1 ", diameter, " ", op->corner,
        " 0. 0. ", tool, " ", tool, " ", w->output_feed, " ",
        down, " ", up, " ", rpm,
        " 1 2\r\n20006\r\n0 0. 0. 0. 0. 0. 0. 0.\r\n"
        "20007\r\n0. ", op->length, " 77. 76. 25. 50. 25. 0 0. 0. 1\r\n"
        "20008\r\n0. 0. 1. 0 0. 0. 0 0. 0.\r\n1001\r\n0 100 2 ", tool,
        " ", tool, " ", tool, " 0 ", rpm, " ", w->output_feed,
        " 1 ", op->first[0], " ", op->first[1], " ", op->first[2],
        " 0. 0. 0. 0 0.\r\n", op->bytes.data, NULL};
    NciBuffer complete = {0};
    size_t capacity = 0;
    if (!emit(&complete, &capacity, parts)) { free(complete.data); return 0; }
    free(op->bytes.data);
    op->bytes = complete; op->capacity = capacity;
    return 1;
}
static void strip_integer_dot(char *s) {
    size_t n = strlen(s);
    if (n && s[n - 1] == '.') s[n - 1] = 0;
}

static void choose_feed(Work *w) {
    NciReport *r = w->report;
    format_units(r->cls_feed, w->feeds.best.key);
    format_units(r->cls_feed_min, w->feeds.min);
    format_units(r->cls_feed_max, w->feeds.max);
    strip_integer_dot(r->cls_feed);
    strip_integer_dot(r->cls_feed_min);
    strip_integer_dot(r->cls_feed_max);
    r->multiple_feeds = w->feeds.used > 1;
}
static int line_move(Work *w, Operation *op, char xyz[3][NCI_NUM_SIZE], size_t line) {
    int first = !op->has_move;
    int xy = first || strcmp(op->previous[0], xyz[0]) || strcmp(op->previous[1], xyz[1]);
    if (first) for (int i = 0; i < 3; ++i) strcpy(op->first[i], xyz[i]);
    /* Only a known previous endpoint establishes a Z direction or zero length. */
    if (!xy) {
        int64_t dz = units(xyz[2]) - units(op->previous[2]);
        if (!dz) return ERROR_AT(w->error, line, L"GOTO 零长直线段，四位小数下与上一终点重合。");
        const char *z_feed = w->options.override_feed ? w->output_feed : op->feed;
        if (!record_feed(dz < 0 ? &op->down : &op->up, (uint32_t)units(z_feed)))
            return ERROR_AT(w->error, line, L"统计进给时内存不足。");
    }
    if (w->writing) {
        const char *feed = w->options.override_feed ? w->output_feed : op->feed;
        const char *parts[] = {"1\r\n0 ", xyz[0], " ", xyz[1], " ", xyz[2], " ", feed,
                               xy ? " 3300\r\n" : " 0\r\n", NULL};
        if (!emit(&op->bytes, &op->capacity, parts))
            return ERROR_AT(w->error, line, L"生成 NCI 时内存不足。");
    }
    ++w->report->linear;
    ++op->linear_count;
    if (!record_feed(&w->feeds, (uint32_t)units(op->feed)))
        return ERROR_AT(w->error, line, L"统计进给时内存不足。");
    return 1;
}
static int rapid_move(Work *w, Operation *op, char xyz[3][NCI_NUM_SIZE]) {
    int first = !op->has_move;
    if (first) for (int i = 0; i < 3; ++i) strcpy(op->first[i], xyz[i]);
    if (w->writing) {
        const char *parts[] = {"0\r\n0 ", xyz[0], " ", xyz[1], " ", xyz[2], " -2. 0\r\n", NULL};
        if (!emit(&op->bytes, &op->capacity, parts)) return 0;
    }
    if (!w->report->rapid || units(xyz[2]) < units(w->report->min_rapid_z))
        strcpy(w->report->min_rapid_z, xyz[2]);
    ++w->report->rapid;
    ++op->rapid_count;
    return 1;
}
static int emit_arc(Work *w, Operation *op, char xyz[3][NCI_NUM_SIZE]) {
    if (w->writing) {
        const char *feed = w->options.override_feed ? w->output_feed : op->feed;
        /* NX CLS CIRCLE runs opposite its normal.  Thus +Z is the NCI
           clockwise code 2 and -Z is the counter-clockwise code 3. */
        const char *parts[] = {op->direction > 0 ? "3\r\n0 0 " : "2\r\n0 0 ",
            xyz[0], " ", xyz[1], " ", op->center[0], " ", op->center[1], " ", xyz[2],
            " -1. ", feed, " 0\r\n", NULL};
        if (!emit(&op->bytes, &op->capacity, parts)) return 0;
    }
    ++w->report->arc;
    ++op->arc_count;
    return 1;
}
/* The output grid can span 2e10 units on each axis. Products exceed int64.
   Subtract before converting to floating point so even a one-unit determinant
   or an exact antipode retains its sign. GCC and Zig/Clang both provide this. */
__extension__ typedef __int128 GridProduct;

/* Converting a negative __int128 directly may add then subtract 2^64
   in the compiler runtime. At x87 PC53 that can erase a small determinant.
   Products are bounded by 8e20, so both unsigned chunks fit exactly. */
static long double grid_value(GridProduct p) {
    GridProduct magnitude = p < 0 ? -p : p;
    int64_t high = (int64_t)(magnitude >> 32);
    long double value = high * 4294967296.0L + (uint32_t)magnitude;
    return p < 0 ? -value : value;
}

/* Same squared-distance comparison as radius_bounds in grid units. */
static int grid_radius_ok(GridVector v, int64_t r) {
    int64_t tolerance = r < 100 ? 100 : r > 10000 ? 10000 : r;
    int64_t lower = 100 * r > tolerance ? 100 * r - tolerance : 0;
    int64_t upper = 100 * r + tolerance;
    GridProduct d2 = ((GridProduct)v.x * v.x + (GridProduct)v.y * v.y) * 10000;
    return d2 > 0 && d2 >= (GridProduct)lower * lower && d2 <= (GridProduct)upper * upper;
}

static int decimal_geometry(Operation *op, char raw[][NCI_NUM_SIZE],
                            GridVector a, GridVector b, DecProducts *p) {
    DecVector center = {dec_text(op->raw_center[0], MM_WORDS), dec_text(op->raw_center[1], MM_WORDS)};
    DecVector start = local_xy(op->raw_previous, &center), end = local_xy(raw, &center);
    RadiusBounds bounds = radius_bounds(op->radius);
    int status = check_radius(&start, a, &bounds);
    if (status == RADIUS_OK) status = check_radius(&end, b, &bounds);
    if (status == RADIUS_OK) *p = vector_products(&start, &end);
    return status;
}

static int split_z(const char *start, const char *end, int eighths, long double sweep,
                   const DecProducts *products, GridVector a, GridVector b,
                   int64_t *result) {
    if (!eighths && !strcmp(start, end)) eighths = 4;
    if (eighths) {
        if (on_grid(start) && on_grid(end)) {
            int64_t sum = eighths * units(start) + 4 * units(end);
            int divisor = eighths + 4;
            *result = (sum + (sum < 0 ? -1 : 1) * (divisor / 2)) / divisor;
        } else {
            *result = decimal_rational_z(start, end, eighths);
        }
        return 1;
    }
    const long double pi = 3.141592653589793238462643383279502884L;
    long double zs = decimal_value(start) * 10000;
    long double ze = decimal_value(end) * 10000;
    long double z = zs + (ze - zs) * (pi / (pi + sweep));
    int64_t lower = (int64_t)z - (z < 0);
    /* This conservative PC53 error budget only selects the slow path. It
       never changes a rounding threshold. Include large cancelling pitches. */
    long double guard = 512 * DBL_EPSILON * (1 + absolute(zs) + absolute(ze));
    long double offset = z - lower - 0.5L;
    if (absolute(offset) > guard) {
        *result = lower + (offset > 0);
        return 1;
    }
    if (products) return resolve_z(start, end, products, lower, result);
    DecProducts grid = grid_products(a, b);
    return resolve_z(start, end, &grid, lower, result);
}

static int arc_move(Work *w, Operation *op, char xyz[3][NCI_NUM_SIZE], char raw[3][NCI_NUM_SIZE]) {
    size_t line = op->circle_line;
    int64_t cx = units(op->center[0]), cy = units(op->center[1]);
    GridVector a = {units(op->previous[0]) - cx, units(op->previous[1]) - cy};
    GridVector b = {units(xyz[0]) - cx, units(xyz[1]) - cy};
    const wchar_t *radius_error = L"CIRCLE 起点或终点在圆心，或半径误差超限（容差为半径的 1%，最小 0.0001、最大 0.01 mm）。";
    GridProduct printed_cross = op->direction * ((GridProduct)a.x * b.y - (GridProduct)a.y * b.x);
    GridProduct printed_dot = (GridProduct)a.x * b.x + (GridProduct)a.y * b.y;
    int grid = op->center_on_grid && on_grid(op->radius) && on_grid(op->raw_previous[0]) &&
               on_grid(op->raw_previous[1]) && on_grid(raw[0]) && on_grid(raw[1]);
    long double cross, dot;
    DecProducts products;
    if (grid) {
        int64_t r = units(op->radius);
        if (!grid_radius_ok(a, r) || !grid_radius_ok(b, r))
            return ERROR_AT(w->error, line, radius_error);
        cross = grid_value(printed_cross);
        dot = grid_value(printed_dot);
    } else {
        int status = decimal_geometry(op, raw, a, b, &products);
        if (status == RADIUS_OUTSIDE) return ERROR_AT(w->error, line, radius_error);
        if (status == RADIUS_DISTORTED)
            return ERROR_AT(w->error, line, L"CIRCLE 径向量过短或舍入后半径失真，径长变化超过原径长的 50%。");
        int scale = products.cross.n > products.dot.n ? products.cross.n : products.dot.n;
        cross = products.cross.sign ? op->direction * product_value(&products.cross, scale) : 0;
        dot = product_value(&products.dot, scale);
        if ((!cross && products.cross.sign) || (!dot && products.dot.sign))
            return ERROR_AT(w->error, line, L"CIRCLE 径向量夹角无法可靠判定。");
    }

    /* Only identical canonical CLS coordinates specify a full revolution.
       Neither floating-point equality nor equal printed coordinates suffice. */
    int full = !strcmp(op->raw_previous[0], raw[0]) && !strcmp(op->raw_previous[1], raw[1]);
    int split = full;
    int eighths = full ? 4 : 0;  /* exact remaining sweep in 45-degree units, if known */
    long double sweep = 0;
    if (!full) {
        if ((!cross && dot > 0) || (!printed_cross && printed_dot > 0))
            return ERROR_AT(w->error, line, L"CIRCLE 非整圆的零扫角弧。");

        /* A split starts with an exact half-turn on the grid. Check the
           remaining segment from the antipode, i.e. negate both products.
           It must have a positive sweep and must not wrap through 360°. */
        split = cross < 0;
        if (split) {
            cross = -cross; dot = -dot;
            printed_cross = -printed_cross; printed_dot = -printed_dot;
        }
        if (printed_cross < 0 || (split && !printed_cross))
            return ERROR_AT(w->error, line, L"CIRCLE 四位小数舍入后扫角翻转或拆分段退化。");
        if (split) {
            if (!dot) eighths = 2;
            else if (grid ? printed_cross == (printed_dot < 0 ? -printed_dot : printed_dot)
                          : !magnitude_cmp(&products.cross, &products.dot))
                eighths = dot > 0 ? 1 : 3;
        }
        /* On-grid source and output products coincide. Only an oblique
           split then needs an angle, for its Z interpolation. */
        if (!grid || (split && !eighths)) sweep = atan2l(cross, dot);
        if (!grid) {
            long double printed = atan2l(grid_value(printed_cross), grid_value(printed_dot));
            long double diff = absolute(printed - sweep) - 0.01L * sweep;
            /* Cover product scaling and atan2 at PC53. The guard selects
               decimal recomputation only, never a wider acceptance limit. */
            long double guard = 512 * DBL_EPSILON * (printed + sweep);
            int comparison = diff > 0 ? 1 : -1;
            if (absolute(diff) <= guard)
                comparison = compare_sweeps(&products, a, b, split);
            if (!comparison)
                return ERROR_AT(w->error, line, L"CIRCLE 分段扫角误差过于接近 1% 分界，无法可靠判定。");
            if (comparison > 0)
                return ERROR_AT(w->error, line, L"CIRCLE 四位小数舍入后分段扫角误差超过 1%。");
        }
    }
    if (split) {
        char mid[3][NCI_NUM_SIZE];
        format_units(mid[0], cx - a.x);
        format_units(mid[1], cy - a.y);
        int64_t z;
        if (!split_z(op->raw_previous[2], raw[2], eighths, sweep, grid ? NULL : &products,
                     a, b, &z))
            return ERROR_AT(w->error, line, L"CIRCLE 螺旋对径点 Z 过于接近舍入边界，无法可靠判定。");
        format_units(mid[2], z);
        if (!emit_arc(w, op, mid))
            return ERROR_AT(w->error, line, L"生成 NCI 时内存不足。");
    }
    if (!emit_arc(w, op, xyz) || !record_feed(&w->feeds, (uint32_t)units(op->feed)))
        return ERROR_AT(w->error, line, L"生成 NCI 时内存不足。");
    op->pending_circle = 0;
    return 1;
}
static int finish_operation(Work *w, size_t line) {
    Operation *op = current(w);
    if (!op) return ERROR_AT(w->error, line, L"END-OF-PATH 没有对应的活动工序。");
    if (op->pending_circle) return ERROR_AT(w->error, op->circle_line, L"CIRCLE 后缺少紧随的 GOTO。");
    if (!op->has_move) return ERROR_AT(w->error, line, L"工序没有 GOTO 移动。");
    if (op->linear_count + op->arc_count == 0)
        return ERROR_AT(w->error, line, L"没有直线或圆弧切削移动。");
    if (w->writing && !append(&op->bytes, &op->capacity, "1003\r\n0. 0. 0.\r\n"))
        return ERROR_AT(w->error, line, L"生成 NCI 时内存不足。");
    if (w->report->operations && !op->load_seen) w->report->inherited_tool = 1;
    if (!w->report->operations) strcpy(w->report->cls_tool, w->tool_text);
    else if (strcmp(w->report->cls_tool, w->tool_text)) w->report->multiple_tools = 1;
    strcpy(op->tool, w->tool_text);
    if (!*op->diameter) w->report->missing_diameter = 1;
    if (!*op->rpm) w->report->missing_rpm = 1;
    if (!op->named) w->report->anonymous_operation = 1;
    if (!op->last_rapid) w->report->missing_retract = 1;
    w->state = AFTER_PATH;
    ++w->report->operations;
    return 1;
}

static int parse_circle(Work *w, Operation *op, Span fields, size_t line) {
    if (!op || op->pending_rapid || !op->feed[0] || !op->has_move)
        return ERROR_AT(w->error, line, L"CIRCLE 需要已有起点和当前 FEDRAT 进给。");
    op->center_on_grid = 1;
    for (int i = 0; i < 3; ++i) {
        if (!number(take(&fields, ','), op->center[i]))
            return ERROR_AT(w->error, line, L"CIRCLE 缺少有效的圆心坐标。");
        if (!within(op->center[i], "1000000"))
            return ERROR_AT(w->error, line, L"CIRCLE 圆心坐标绝对值超过 1000000 mm。");
        if (i < 2) {
            strcpy(op->raw_center[i], op->center[i]);
            if (!on_grid(op->center[i])) op->center_on_grid = 0;
        }
        measure(op->center[i]);
    }
    char normal[NCI_NUM_SIZE];
    for (int i = 0; i < 3; ++i) {
        if (!number(take(&fields, ','), normal))
            return ERROR_AT(w->error, line, L"CIRCLE 缺少有效的法向量。");
        if (!component_ok(normal, i == 2, 1))
            return ERROR_AT(w->error, line, L"CIRCLE 仅支持法向 (0,0,1) 或 (0,0,-1)。");
    }
    op->direction = normal[0] == '-' ? 1 : -1;
    if (!number(take(&fields, ','), op->radius) || !positive(op->radius) || !within(op->radius, "1000000"))
        return ERROR_AT(w->error, line, L"CIRCLE 半径必须大于 0 且不超过 1000000 mm。");
    while (fields.p) {
        char extra[NCI_NUM_SIZE];
        if (!number(take(&fields, ','), extra))
            return ERROR_AT(w->error, line, L"CIRCLE 含无效的附加字段。");
    }
    op->pending_circle = 1; op->circle_line = line;
    return 1;
}

static int parse_load(Work *w, Operation *op, Span fields, size_t line) {
    if (!op || op->has_move) return ERROR_AT(w->error, line, L"LOAD/TOOL 必须位于本工序移动之前。");
    if (!equal(take(&fields, ','), "TOOL")) return ERROR_AT(w->error, line, L"LOAD 仅支持 LOAD/TOOL,n,ADJUST,m。");
    char adjust[NCI_NUM_SIZE];
    if (!parse_tool_number(take(&fields, ','), w->tool_text) ||
        !equal(take(&fields, ','), "ADJUST") ||
        !parse_tool_number(take(&fields, ','), adjust) || fields.p)
        return ERROR_AT(w->error, line, L"LOAD/TOOL,n,ADJUST,m 格式无效，刀号和 ADJUST 须为 1 至 2147483647 的整数。");
    if (op->load_seen) return ERROR_AT(w->error, line, L"同一工序重复 LOAD/TOOL。");
    op->load_seen = 1;
    if (strcmp(w->tool_text, adjust)) w->report->load_adjust_mismatch = 1;
    return 1;
}
static int parse_spindle(Work *w, Operation *op, Span fields, size_t line) {
    if (op->has_move) return ERROR_AT(w->error, line, L"SPINDL 必须位于本工序移动之前。");
    if (*op->rpm) return ERROR_AT(w->error, line, L"同一工序重复 SPINDL。");
    if (!equal(take(&fields, ','), "RPM") ||
        !parameter(take(&fields, ','), op->rpm, "100000"))
        return ERROR_AT(w->error, line, L"SPINDL/RPM 转速须在 0.0001 至 100000 rpm 之间。");
    Span direction = take(&fields, ',');
    if (equal(direction, "CCLW"))
        return ERROR_AT(w->error, line, L"SPINDL 反转 CCLW 的 NCI 主轴方向字段未确认，拒绝转换。");
    if (!equal(direction, "CLW") || fields.p)
        return ERROR_AT(w->error, line, L"SPINDL 仅支持 SPINDL/RPM,n,CLW。");
    rpm_format(op->rpm);
    if (!w->report->cls_rpm[0]) strcpy(w->report->cls_rpm, op->rpm);
    else if (strcmp(w->report->cls_rpm, op->rpm)) w->report->multiple_rpms = 1;
    w->report->spindle_direction_unknown = 1;
    return 1;
}
static int parse_tldata(Work *w, Operation *op, Span fields, size_t line) {
    if (*op->diameter || op->has_move)
        return ERROR_AT(w->error, line, L"TLDATA 只能在每个工序移动前出现一次。");
    if (!equal(take(&fields, ','), "MILL") ||
        !parameter(take(&fields, ','), op->diameter, "1000"))
        return ERROR_AT(w->error, line, L"TLDATA/MILL 刀径须在 0.0001 至 1000 mm 之间。");
    measure(op->diameter);
    for (size_t i = 0; fields.p; ++i) {
        char value[NCI_NUM_SIZE];
        if (!number(take(&fields, ','), value))
            return ERROR_AT(w->error, line, L"TLDATA 含无效数值字段。");
        if (i >= 2) continue;
        if (*value == '-' || !within(value, "1000000"))
            return ERROR_AT(w->error, line, L"TLDATA 圆角和长度须在 0 至 1000000 mm 之间。");
        if (positive(value)) {
            measure(value);
            strcpy(i == 0 ? op->corner : op->length, value);
        }
    }
    if (!*w->report->cls_diameter) {
        strcpy(w->report->cls_diameter, op->diameter);
        strip_integer_dot(w->report->cls_diameter);
    } else if (units(w->report->cls_diameter) != units(op->diameter))
        w->report->multiple_diameters = 1;
    return 1;
}

static int parse(Work *w, const char *src, size_t size) {
    size_t pos = 0;
    if (size >= 3 && !memcmp(src, "\xef\xbb\xbf", 3)) pos = 3;
    while (pos < size) {
        size_t start = pos, line = ++w->report->lines;
        while (pos < size && src[pos] != '\r' && src[pos] != '\n') {
            if (!src[pos]) return ERROR_AT(w->error, line, L"CLS 中含有无效的 NUL 字节。");
            ++pos;
        }
        Span record = trim((Span){src + start, pos - start});
        if (pos < size && src[pos] == '\r') ++pos;
        if (pos < size && src[pos] == '\n') ++pos;
        if (!record.n || (record.n >= 2 && !memcmp(record.p, "$$", 2))) continue;
        Span fields = record;
        Span name = take(&fields, '/');
        if (w->state == AFTER_PATH && !record_is(name, "TOOL PATH"))
            return fail(w->error, line, L"END-OF-PATH 后仍有内容：", name);
        if (record_is(name, "PAINT")) {
            if (!fields.p) return ERROR_AT(w->error, line, L"PAINT 缺少斜杠。");
            ++w->report->paint; continue;
        }
        if (w->state == IN_PATH && current(w)->pending_circle && !record_is(name, "GOTO"))
            return fail(w->error, line, L"CIRCLE 后应紧接 GOTO，实际为", name);
        if (w->state == IN_PATH && current(w)->pending_rapid && !record_is(name, "GOTO") && !record_is(name, "FEDRAT"))
            return fail(w->error, line, L"RAPID 后应为 GOTO 或 FEDRAT，实际为", name);

        if (record_is(name, "TOOL PATH")) {
            if (w->state == IN_PATH) return ERROR_AT(w->error, line, L"多刀 TOOL PATH 重复或位于工序结束之前。");
            if (!take(&fields, ',').n) return ERROR_AT(w->error, line, L"TOOL PATH 缺少路径名称。");
            if (!new_operation(w)) return ERROR_AT(w->error, line, L"内存不足。");
            current(w)->named = 1;
            continue;
        }
        if (record_is(name, "TLDATA")) {
            if (!ensure_operation(w)) return ERROR_AT(w->error, line, L"内存不足。");
            if (!parse_tldata(w, current(w), fields, line)) return 0;
            continue;
        }
        if (record_is(name, "MSYS")) {
            Operation *op = current(w);
            if (w->state == LEADING_MSYS || (op && (op->seen_msys || op->has_move)))
                return ERROR_AT(w->error, line, L"MSYS 只能在每个工序移动前出现一次。");
            Span check = fields; char v[NCI_NUM_SIZE];
            for (int i = 0; i < 9; ++i) {
                if (!number(take(&check, ','), v)) return ERROR_AT(w->error, line, L"不支持坐标变换，MSYS 需要 9 个数。");
                if (!component_ok(v, i == 3 || i == 7, 0)) return ERROR_AT(w->error, line, L"不支持坐标变换，MSYS 要求单位阵。");
            }
            if (check.p) return ERROR_AT(w->error, line, L"不支持坐标变换，MSYS 需要 9 个数。");
            /* A leading identity MSYS can precede a name or an anonymous
               operation. Alone it does not establish an active operation. */
            if (op) op->seen_msys = 1;
            else w->state = LEADING_MSYS;
            continue;
        }
        if (record_is(name, "SPINDL")) {
            if (!ensure_operation(w)) return ERROR_AT(w->error, line, L"内存不足。");
            if (!parse_spindle(w, current(w), fields, line)) return 0;
            continue;
        }
        if (record_is(name, "LOAD")) {
            if (!ensure_operation(w)) return ERROR_AT(w->error, line, L"内存不足。");
            if (!parse_load(w, current(w), fields, line)) return 0;
            continue;
        }
        if (record_is(name, "RAPID") && !fields.p) {
            if (!ensure_operation(w)) return ERROR_AT(w->error, line, L"内存不足。");
            current(w)->pending_rapid = 1;
            current(w)->feed[0] = 0; /* RAPID clears only the preceding feed. */
            continue;
        }
        if (record_is(name, "FEDRAT")) {
            if (!ensure_operation(w)) return ERROR_AT(w->error, line, L"内存不足。");
            Span first = take(&fields, ',');
            char feed[NCI_NUM_SIZE];
            /* NX can omit MMPM even on the first feed of an operation. */
            int explicit_unit = equal(first, "MMPM");
            if (!explicit_unit && fields.p)
                return fail(w->error, line, L"FEDRAT 仅支持 MMPM，不支持单位或多余字段", first);
            Span value = explicit_unit ? fields : first;
            if (!parameter(value, feed, "100000"))
                return fail(w->error, line, L"FEDRAT 进给须在 0.0001 至 100000 mm/min 之间。", value);
            measure(feed);
            strcpy(current(w)->feed, feed);
            continue;
        }
        if (record_is(name, "CIRCLE")) {
            if (!ensure_operation(w)) return ERROR_AT(w->error, line, L"内存不足。");
            if (!parse_circle(w, current(w), fields, line)) return 0;
            continue;
        }
        if (record_is(name, "GOTO")) {
            if (!ensure_operation(w)) return ERROR_AT(w->error, line, L"内存不足。");
            Operation *op = current(w);
            char xyz[3][NCI_NUM_SIZE];
            char raw[3][NCI_NUM_SIZE];
            int goto_result = parse_goto(fields, xyz, raw);
            if (goto_result == 3) return ERROR_AT(w->error, line, L"GOTO 坐标绝对值超过 1000000 mm。");
            if (goto_result == 2) return ERROR_AT(w->error, line, L"五轴 GOTO 不支持，刀轴须为 (0,0,1)。");
            if (!goto_result) return ERROR_AT(w->error, line, L"GOTO 需要 3 个有限 XYZ 坐标，刀轴仅支持 (0,0,1)。");
            op->last_rapid = op->pending_rapid;
            if (op->pending_circle) {
                if (!arc_move(w, op, xyz, raw)) return 0;
            } else if (op->pending_rapid) {
                if (!rapid_move(w, op, xyz)) return ERROR_AT(w->error, line, L"生成 NCI 时内存不足。");
                op->pending_rapid = 0;
            } else if (*op->feed) {
                if (!line_move(w, op, xyz, line)) return 0;
            } else return ERROR_AT(w->error, line, L"GOTO 前缺少 RAPID 或 FEDRAT。");
            for (int i = 0; i < 3; ++i) {
                strcpy(op->previous[i], xyz[i]);
                strcpy(op->raw_previous[i], raw[i]);
            }
            op->has_move = 1;
            continue;
        }
        if (record_is(name, "END-OF-PATH") && !fields.p) {
            if (!finish_operation(w, line)) return 0;
            continue;
        }
        return fail(w->error, line, L"不支持的 CLS 记录或格式：", name);
    }
    if (w->state == IN_PATH) return ERROR_AT(w->error, w->report->lines + 1, L"文件已结束，缺少 END-OF-PATH。");
    if (w->state != AFTER_PATH) return ERROR_AT(w->error, w->report->lines + 1, L"文件缺少 END-OF-PATH 或工序。");
    choose_feed(w);
    w->report->low_rapid = w->report->rapid && units(w->report->min_rapid_z) <= 10000;
    strip_integer_dot(w->report->min_rapid_z);
    if (!w->report->operations) return ERROR_AT(w->error, w->report->lines + 1, L"没有有效工序。");
    return 1;
}

static int validate_params(Work *w, NciError *e) {
    const char *values[3] = {w->options.values.feed, w->options.values.rpm, w->options.values.diameter};
    char *out[3] = {w->output_feed, w->output_rpm, w->output_diameter};
    const wchar_t *why[3] = {L"进给须在 0.0001 至 100000 mm/min 之间。",
        L"转速须在 0.0001 至 100000 rpm 之间。", L"刀具直径须在 0.0001 至 1000 mm 之间。"};
    for (int i = 0; i < 3; ++i) {
        if (!values[i] || !parameter((Span){values[i], strlen(values[i])}, out[i],
                                     i == 2 ? "1000" : "100000"))
            return ERROR_AT(e, 0, why[i]);
    }
    if (w->options.override_tool) {
        if (!w->options.tool_number ||
            !parse_tool_number((Span){w->options.tool_number, strlen(w->options.tool_number)},
                               w->output_tool))
            return ERROR_AT(e, 0, L"覆盖刀具号须为 1 至 2147483647 的正整数，展开指数后数值必须恰为整数。");
    }
    measure(w->output_feed); rpm_format(w->output_rpm); measure(w->output_diameter);
    return 1;
}
static void warnings(Work *w) {
    NciReport *r = w->report;
    r->override_feed = w->options.override_feed;
    r->mode = w->options.mode;
    strcpy(r->feed, w->output_feed); strcpy(r->rpm, w->output_rpm); strcpy(r->diameter, w->output_diameter);
    r->diameter_changed = *r->cls_diameter && !r->multiple_diameters &&
        units(r->cls_diameter) != units(w->output_diameter);
    r->rpm_changed = *r->cls_rpm && !r->multiple_rpms && strcmp(r->cls_rpm, w->output_rpm);
    r->feed_changed = r->override_feed &&
        (r->multiple_feeds || w->feeds.best.key != units(w->output_feed));
    r->override_tool = w->options.override_tool;
    if (r->override_tool) {
        strcpy(r->tool_override_from, r->cls_tool);
        strcpy(r->tool_override_to, w->output_tool);
        r->tool_override_multiple = r->multiple_tools;
    }
}
static void free_ops(Work *w) {
    for (size_t i = 0; i < w->op_count; ++i) {
        free(w->ops[i].bytes.data);
        free(w->ops[i].down.entries);
        free(w->ops[i].up.entries);
    }
    free(w->ops);
    free(w->feeds.entries);
}
static int combine(Work *w, NciBuffers *out) {
    size_t cap = 0; NciBuffer combined = {0};
    for (size_t i = 0; i < w->op_count; ++i) {
        NciBuffer *b = &w->ops[i].bytes;
        size_t tail = strlen("1003\r\n0. 0. 0.\r\n");
        size_t n = b->size;
        if (i + 1 < w->op_count) { if (n < tail) { free(combined.data); return 0; } n -= tail; }
        char *tmp = malloc(n + 1);
        if (!tmp) { free(combined.data); return 0; }
        memcpy(tmp, b->data, n); tmp[n] = 0;
        if (!append(&combined, &cap, tmp)) { free(tmp); free(combined.data); return 0; }
        free(tmp);
    }
    out->items = malloc(sizeof *out->items);
    if (!out->items) { free(combined.data); return 0; }
    out->items[0] = combined; out->count = 1; return 1;
}
static size_t render_report(const Work *w, wchar_t *dest, size_t capacity);
static int run(const char *src, size_t size, const NciOptions *options,
               NciBuffers *outputs, NciReport *report, NciError *error, int writing) {
    if (!error || !report) return 0;
    memset(report, 0, sizeof *report); memset(error, 0, sizeof *error);
    if (outputs) *outputs = (NciBuffers){0};
    if (!src || (writing && (!options || !outputs))) return ERROR_AT(error, 0, L"缺少输入或参数。");
    Work w; memset(&w, 0, sizeof w); w.writing = writing; w.report = report; w.error = error;
    if (options) {
        w.options = *options;
        if (w.options.mode != NCI_SPLIT_OPERATIONS && w.options.mode != NCI_SINGLE_FILE)
            return ERROR_AT(error, 0, L"输出模式无效。");
    }
    strcpy(w.tool_text, "1");
    if (writing && !validate_params(&w, error)) return 0;
    if (!parse(&w, src, size)) { free_ops(&w); return 0; }
    if (writing) {
        warnings(&w);
        for (size_t i = 0; i < w.op_count; ++i)
            if (!write_header(&w.ops[i], &w)) goto no_memory;
    }
    size_t chars = render_report(&w, NULL, 0);
    if (chars >= SIZE_MAX / sizeof(wchar_t)) goto no_memory;
    report->text = malloc((chars + 1) * sizeof(wchar_t));
    if (!report->text) goto no_memory;
    render_report(&w, report->text, chars + 1);
    /* A single operation already has a complete header and tail. Transfer
       its buffer directly instead of making two full-size copies. */
    if (writing && w.options.mode == NCI_SINGLE_FILE && w.op_count > 1) {
        if (!combine(&w, outputs)) goto no_memory;
    } else if (writing) {
        if (w.op_count > SIZE_MAX / sizeof *outputs->items) goto no_memory;
        outputs->items = malloc(w.op_count * sizeof *outputs->items);
        if (!outputs->items) goto no_memory;
        outputs->count = w.op_count;
        for (size_t i = 0; i < w.op_count; ++i) {
            outputs->items[i] = w.ops[i].bytes;
            w.ops[i].bytes = (NciBuffer){0};
        }
    }
    free_ops(&w);
    return 1;
no_memory:
    nci_free_report(report);
    free_ops(&w);
    return ERROR_AT(error, 0, L"生成 NCI 或报告时内存不足。");
}

int nci_scan(const char *src, size_t size, NciReport *report, NciError *error) {
    return run(src, size, NULL, NULL, report, error, 0);
}
int nci_convert_v2(const char *src, size_t size, const NciOptions *options,
                   NciBuffers *outputs, NciReport *report, NciError *error) {
    return run(src, size, options, outputs, report, error, 1);
}
int nci_convert(const char *src, size_t size, const NciParams *params,
                NciBuffer *output, NciReport *report, NciError *error) {
    if (!output) return ERROR_AT(error, 0, L"缺少输出缓冲区。");
    *output = (NciBuffer){0};
    if (!params) return ERROR_AT(error, 0, L"缺少输入或参数。");
    NciOptions options = {*params, 1, NCI_SINGLE_FILE, 0, NULL};
    NciBuffers all = {0};
    if (!nci_convert_v2(src, size, &options, &all, report, error)) return 0;
    if (all.count != 1) { nci_free_report(report); nci_free_all(&all); return ERROR_AT(error, 0, L"多工序输出失败。"); }
    *output = all.items[0]; free(all.items); return 1;
}
void nci_free(NciBuffer *output) {
    if (output) { free(output->data); *output = (NciBuffer){0}; }
}
void nci_free_all(NciBuffers *outputs) {
    if (!outputs) return;
    for (size_t i = 0; i < outputs->count; ++i) free(outputs->items[i].data);
    free(outputs->items); *outputs = (NciBuffers){0};
}

void nci_report_text(const NciReport *r, wchar_t text[NCI_REPORT_SIZE]) {
    Text t = {text, NCI_REPORT_SIZE, 0};
    *text = 0;
    if (r->text) wide(&t, r->text);
}
void nci_free_report(NciReport *r) {
    if (r) { free(r->text); r->text = NULL; }
}
static void display_measure(Text *t, const char *s) {
    while (*s) {
        if (*s != '.' || s[1]) putw_char(t, (wchar_t)*s);
        ++s;
    }
}
static size_t render_report(const Work *w, wchar_t *dest, size_t capacity) {
    const NciReport *r = w->report;
    Text t = {dest, capacity, 0};
    wide(&t, L"v2.8.2  工序 "); count(&t, r->operations);
    wide(&t, L"    总行数 "); count(&t, r->lines);
    wide(&t, L"    忽略 PAINT "); count(&t, r->paint);
    wide(&t, L"\r\n快速移动 "); count(&t, r->rapid);
    wide(&t, L"    直线移动 "); count(&t, r->linear);
    wide(&t, L"    圆弧移动 "); count(&t, r->arc);
    wide(&t, L"\r\n最低快速移动终点 Z ");
    if (r->rapid) { narrow(&t, r->min_rapid_z); wide(&t, L" mm"); }
    else wide(&t, L"无快速段");
    if (r->low_rapid) wide(&t, L"    警告：快速移动直达低位，请核对安全间隙。");
    wide(&t, r->multiple_diameters ? L"\r\n首个 CLS 刀径 " : L"\r\nCLS 刀径 "); if (*r->cls_diameter) { narrow(&t, r->cls_diameter); wide(&t, L" mm"); } else wide(&t, L"未提供");
    wide(&t, L"    CLS 进给 "); if (*r->cls_feed) { narrow(&t, r->cls_feed); wide(&t, L" mm/min"); } else wide(&t, L"未提供");
    if (*r->cls_feed_min) { wide(&t, L"（范围 "); narrow(&t, r->cls_feed_min); wide(&t, L"-"); narrow(&t, r->cls_feed_max); wide(&t, L"）"); }
    if (*r->cls_rpm) { wide(&t, r->multiple_rpms ? L"    首个 CLS 转速 " : L"    CLS 转速 "); narrow(&t, r->cls_rpm); wide(&t, L" rpm"); }
    if (*r->cls_tool) {
        wide(&t, r->multiple_tools ? L"    首工序刀号 " : L"    刀号 ");
        narrow(&t, r->cls_tool);
        if (r->multiple_tools) wide(&t, L"（后续工序有换刀）");
    }
    if (r->override_tool) {
        wide(&t, L"\r\n刀号覆盖：");
        narrow(&t, r->tool_override_from);
        wide(&t, L"→");
        narrow(&t, r->tool_override_to);
        if (r->tool_override_multiple)
            wide(&t, L"    警告：多刀号已统一为覆盖值。");
    }
    if (*r->feed) {
        wide(&t, L"\r\n头段名义进给 "); display_measure(&t, r->feed); wide(&t, L" mm/min");
        wide(&t, r->override_feed ? L"    全部切削段使用设置的进给。" : L"    切削段保留 CLS 逐段进给。");
        wide(&t, r->mode == NCI_SINGLE_FILE ? L"  单文件输出。" : L"  按工序分文件输出。");
    }
    if (r->multiple_diameters) wide(&t, L"\r\n警告：有多个 TLDATA 刀径，逐工序使用 CLS 刀径，有记录时忽略刀径框值。");
    else if (r->diameter_changed) wide(&t, L"\r\n警告：TLDATA 刀径不一致，以界面设置为准（CLI 使用参数值）。");
    if (r->multiple_rpms) wide(&t, L"\r\n警告：有多个 SPINDL 转速，逐工序使用 CLS 转速，有记录时忽略转速框值。");
    else if (r->rpm_changed) wide(&t, L"\r\n警告：SPINDL 转速不一致，以界面设置为准（CLI 使用参数值）。");
    if (r->feed_changed) wide(&t, L"\r\n警告：CLS 进给与设置不一致，已覆盖为设置的进给。");
    for (size_t i = 0; i < w->op_count; ++i) {
        const Operation *op = w->ops + i;
        if (!op->named) {
            wide(&t, L"\r\n警告：工序 "); count(&t, i + 1);
            wide(&t, L" 无 TOOL PATH 名称（匿名工序），请核对。");
        }
        wide(&t, L"\r\n工序 "); count(&t, i + 1); wide(&t, L"  末段 Z ");
        display_measure(&t, op->previous[2]); wide(&t, L" mm");
        if (!op->last_rapid) wide(&t, L"（警告：末段无退刀）");
        if (w->writing) {
            wide(&t, L"  T");
            narrow(&t, r->override_tool ? r->tool_override_to : op->tool);
            wide(&t, L"  刀径 "); display_measure(&t, header_diameter(op, w));
            wide(&t, L" mm  转速 "); narrow(&t, header_rpm(op, w)); wide(&t, L" rpm");
        }
        if (!*op->diameter) wide(&t, L"  警告：缺少 TLDATA，使用刀径框值。");
        if (!*op->rpm) wide(&t, L"  警告：缺少 SPINDL，使用转速框值。");
        if (op->corner_clamped) {
            wide(&t, L"  警告：圆角超过刀半径，已钳制到 ");
            display_measure(&t, op->corner); wide(&t, L" mm。");
        }
    }
    if (r->load_adjust_mismatch) wide(&t, L"\r\n警告：LOAD 的 ADJUST 与刀号不同，按刀号写入模板字段。");
    if (r->inherited_tool) wide(&t, L"\r\n说明：未指定 LOAD 的后续工序沿用上一工序刀号。");
    wide(&t, L"\r\n主轴方向字段未确认，CLW 保持模板值，拒绝 CCLW 反转。");
    wide(&t, L"\r\n待 MC9.1 实测：圆弧扫角、cflg 语义、圆弧进给显式写值、单文件多工序拼法（重复头段）、1016 编号、1050 日期和路径（未写入来源信息）。");
    wide(&t, L"\r\n20004 三项进给、圆角和长度字段为推断，请用 Backplot / Verify 复核。");
    return t.used;
}
