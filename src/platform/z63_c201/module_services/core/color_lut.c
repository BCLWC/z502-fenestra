#include "color_lut.h"
#include "lut_grade.h"
#include "lut_live.h"
#include "lut_log.h"
#include "lut_pair.h"
#include "../lut_probe.h"
#include "fenestra_memory.h"
#include <stdatomic.h>

enum { CACHE_BITS = 5u, SEEN = 16u, WAITS = 2000u, SAMPLES = 8u, CACHE_NODES = 17u * 17u * 17u };

/* Everything without _Atomic belongs to whoever holds `lock`: a request, or the task that encodes a picture.
 * Requests never wait for it (FX_BUSY). stop() may not fail, so it leaves `drop` for the next holder. */
static _Atomic uint32_t lock, drop, active, neutral;
static LutTable *table, *stage;
static LutFine *fine;                           /* `table` for pictures, or none */
static LutFine *held;                           /* an old one that the second core may still be reading */
static uint32_t stage_room;                     /* the nodes that fit in `stage` */
static uint32_t *words;
static LutCache cache;
static uint32_t flags;
static _Atomic uint32_t active_crc;
static uint32_t stage_bytes, stage_flags, stage_crc;
static union { ColorLutGrade grade; uint8_t bytes[sizeof(ColorLutGrade)]; } coming;
static uint32_t coming_on, graded;              /* a grade is being received, its domain; photos have one */
static uint32_t by_grade;                       /* photos that had a grade before the table came */
typedef struct { uint64_t id, sum; uint32_t size, hash, whole, used; } Seen;
static Seen seen[SEEN];
static uint32_t seen_time;
static _Atomic uint32_t staged, generation, applied, repeated, skipped, last_skip, last_format, last_size, last_us;

static void set(_Atomic uint32_t *at, uint32_t value) { atomic_store_explicit(at, value, memory_order_relaxed); }
static uint32_t get(_Atomic uint32_t *at) { return atomic_load_explicit(at, memory_order_relaxed); }
static void count(_Atomic uint32_t *at) { atomic_fetch_add_explicit(at, 1u, memory_order_relaxed); }

static void give(void *memory) { if (memory) fx_color_lut_give(memory); }

/* While one is held no picture gets the second core, so there is never another one that it could be reading. */
static void give_fine(void)
{
    if (fine && !held && !fx_lut_pair_leave()) held = fine;
    else give(fine);
    fine = 0;
}
static int nothing_held(void)
{
    if (held && fx_lut_pair_quiet()) { give(held); held = 0; }
    return !held;
}

static void give_table(void)
{
    give(table);
    give_fine();
    give(words);
    table = 0;
    words = 0;
}

static void drop_stage(void)
{
    give(stage);
    stage = 0;
    coming_on = 0u;
    set(&staged, 0u);
}

static void stock(void)
{
    atomic_store(&active, 0u);
    fx_lut_live_stop();
    (void)fx_lut_grade_set(0);
    if (table || graded) count(&generation);
    graded = 0u;
    give_table();
    set(&active_crc, 0u);
}

static int take_lock(void)
{
    uint32_t open = 0u;
    if (!atomic_compare_exchange_strong(&lock, &open, 1u)) return 0;
    (void)nothing_held();
    if (atomic_exchange(&drop, 0u)) { stock(); drop_stage(); }
    return 1;
}

static void open_lock(void)
{
    do atomic_store(&lock, 0u); while (atomic_load(&drop) && take_lock());
}

void fx_color_lut_stop(void)
{
    fx_lut_log_stop();
    atomic_store(&active, 0u);
    (void)fx_lut_grade_set(0);
    fx_lut_live_stop();
    atomic_store(&drop, 1u);
    if (take_lock()) open_lock();
    (void)fx_lut_pair_leave();
}

static _Atomic uint32_t spent_us;
uint32_t fx_color_lut_spent_us(void) { return get(&spent_us); }

/* ---- requests ---- */
static uint32_t crc32(uint32_t crc, const uint8_t *data, uint32_t bytes)
{
    crc = ~crc;
    while (bytes--) {
        crc ^= *data++;
        for (int i = 0; i < 8; ++i) crc = crc >> 1 ^ (0xedb88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

static FxResult begin_grade(const ColorLutBegin *b)
{
    if ((b->domain != COLOR_LUT_DOMAIN_PHOTO && b->domain != COLOR_LUT_DOMAIN_LIVE) || b->grid != COLOR_LUT_GRID_GRADE) return FX_CAPABILITY;
    if ((b->flags & ~(uint32_t)COLOR_LUT_NEUTRAL) || b->bytes != sizeof(coming)) return FX_ARGUMENT;
    if (fx_lut_grade_place() != COLOR_LUT_READY) return FX_STATE;
    if (b->flags && fx_lut_grade_base_place() != COLOR_LUT_READY) return FX_CAPABILITY;
    drop_stage();
    coming_on = b->domain;
    stage_bytes = b->bytes;
    stage_flags = b->flags;
    stage_crc = 0u;
    return FX_OK;
}

static uint32_t nodes_of(uint32_t grid) { return grid * grid * grid; }
static uint32_t size_of(uint32_t grid) { return nodes_of(grid) * COLOR_LUT_NODE_BYTES; }

/* no more than it needs: a small table finds room next to the one in use, which then keeps its cache */
static void take_stage(uint32_t grid)
{
    if (!stage) {
        stage = fx_color_lut_take((uint32_t)(offsetof(LutTable, node) + nodes_of(grid) * sizeof(LutNode)));
        stage_room = stage ? nodes_of(grid) : 0u;
    }
}

/* Most pictures go through it. It stays where it is for the next table. */
static void take_fine(void)
{
    if (!fx_lut_pair_quiet()) give_fine();      /* never build where the second core may be reading */
    if (!fine) fine = fx_color_lut_take((uint32_t)sizeof(*fine));
    if (fine && (uintptr_t)fine % sizeof(uint64_t)) { give(fine); fine = 0; }
    if (fine) lut_fine_build(fine, table);
}

/* Plain pictures are only slower without it. It starts empty: what it knew is about another table, or was given back.
 * A big table has none: with `fine` it takes enough of the camera's memory. */
static void take_cache(void)
{
    if (fine && nodes_of(table->grid) > CACHE_NODES) { give(words); words = 0; return; }
    if (!words) words = fx_color_lut_take(LUT_CACHE_WORDS(CACHE_BITS) * 4u);
    if (words && lut_cache_init(&cache, words, LUT_CACHE_WORDS(CACHE_BITS), CACHE_BITS) != LUT_OK) {
        give(words);
        words = 0;
    }
}

static FxResult begin(const FxServiceRequest *q)
{
    ColorLutBegin b;
    if (q->bytes != sizeof(b)) return FX_ARGUMENT;
    memcpy(&b, q->data, sizeof(b));
    if (b.reserved || (b.flags & ~(uint32_t)(COLOR_LUT_SWAP_CHROMA | COLOR_LUT_NEUTRAL))) return FX_ARGUMENT;
    if (b.kind == COLOR_LUT_KIND_GRADE) return begin_grade(&b);
    if (b.kind != COLOR_LUT_KIND_3D_YCC || b.domain != COLOR_LUT_DOMAIN_PHOTO ||
        b.grid < COLOR_LUT_GRID_MIN || b.grid > COLOR_LUT_GRID_MAX) return FX_CAPABILITY;
    if (b.bytes != size_of(b.grid)) return FX_ARGUMENT;
    if (fx_color_lut_place() != COLOR_LUT_READY) return FX_STATE;
    if (b.flags & COLOR_LUT_NEUTRAL && fx_lut_grade_base_place() != COLOR_LUT_READY) return FX_CAPABILITY;
    if (stage && stage_room < nodes_of(b.grid)) drop_stage();
    take_stage(b.grid);
    if (!stage) {           /* photos matter more than live view */
        fx_lut_live_stop();
        take_stage(b.grid);
        if (!stage && fx_lut_live_leaving()) return FX_BUSY;        /* its memory is on the way */
    }
    if (!stage && words) {  /* the next table matters more than the speed of this one; commit() takes it again */
        give(words);
        words = 0;
        take_stage(b.grid);
        if (!stage) take_cache();
    }
    if (!stage) return FX_BUDGET;
    coming_on = 0u;
    stage->grid = b.grid;
    stage_bytes = b.bytes;
    stage_flags = b.flags;
    stage_crc = 0u;
    set(&staged, 0u);
    return FX_OK;
}

static FxResult chunk(const FxServiceRequest *q)
{
    ColorLutChunk c;
    const uint32_t head = (uint32_t)offsetof(ColorLutChunk, data), at = get(&staged);
    if (!stage && !coming_on) return FX_STATE;
    if (q->bytes < head || q->bytes > sizeof(c)) return FX_ARGUMENT;
    memcpy(&c, q->data, q->bytes);
    if (!c.bytes || c.bytes != q->bytes - head || c.bytes % (coming_on ? 2u : COLOR_LUT_NODE_BYTES)) return FX_ARGUMENT;
    if (c.offset != at || c.bytes > stage_bytes - at) return FX_BOUNDS;
    if (coming_on) {
        memcpy(coming.bytes + at, c.data, c.bytes);
        stage_crc = crc32(stage_crc, c.data, c.bytes);
        set(&staged, at + c.bytes);
        return FX_OK;
    }
    LutNode *node = stage->node + at / COLOR_LUT_NODE_BYTES;
    for (uint32_t i = 0; i < c.bytes; i += COLOR_LUT_NODE_BYTES, ++node) {
        for (uint32_t k = 0; k < 3u; ++k) {
            const uint32_t v = (uint32_t)c.data[i + 2u * k] | (uint32_t)c.data[i + 2u * k + 1u] << 8;
            /* the interpolation relies on it */
            if (v > COLOR_LUT_VALUE_MAX) { drop_stage(); return FX_INTEGRITY; }
            node->v[k] = (int16_t)v;
        }
        node->v[3] = 0;
    }
    stage_crc = crc32(stage_crc, c.data, c.bytes);
    set(&staged, at + c.bytes);
    return FX_OK;
}

/* The table ends first: no photo gets both. */
static FxResult commit_grade(void)
{
    if (!fx_lut_grade_valid(&coming.grade)) { drop_stage(); return FX_INTEGRITY; }
    if (fx_lut_grade_place() != COLOR_LUT_READY) { drop_stage(); return FX_STATE; }
    const uint32_t grade_flags = coming.grade.flags;
    if (stage_flags & COLOR_LUT_NEUTRAL) coming.grade.flags |= LUT_GRADE_NEUTRAL;
    if (coming_on == COLOR_LUT_DOMAIN_LIVE) {
        const FxResult shown = fx_lut_grade_show(&coming.grade);
        if (shown != FX_OK) { coming.grade.flags = grade_flags; return shown; }
        fx_lut_live_stop();                     /* live view never has two */
        drop_stage();
        return FX_OK;
    }
    const int was_table = table != 0;
    const FxResult r = fx_lut_grade_set(&coming.grade);
    if (r != FX_OK) { coming.grade.flags = grade_flags; return r; }     /* FX_BUSY: all of it is still here */
    atomic_store(&active, 0u);
    if (was_table) fx_lut_live_stop();
    give_table();
    graded = 1u;
    set(&active_crc, stage_crc);
    drop_stage();
    count(&generation);
    return FX_OK;
}

static FxResult commit(const FxServiceRequest *q)
{
    ColorLutCommit c;
    if (q->bytes != sizeof(c)) return FX_ARGUMENT;
    memcpy(&c, q->data, sizeof(c));
    if (c.reserved) return FX_ARGUMENT;
    if (!stage && !coming_on) return FX_STATE;
    if (get(&staged) != stage_bytes || c.crc32 != stage_crc) { drop_stage(); return FX_INTEGRITY; }
    if (coming_on) return commit_grade();
    if (fx_color_lut_place() != COLOR_LUT_READY) { drop_stage(); return FX_STATE; }
    fx_lut_grade_no_photos();
    if (!table) {
        LutGradeCount n;
        fx_lut_grade_count(&n);
        by_grade = n.photos;
    }
    graded = 0u;
    fx_lut_live_pause();
    give(table);
    table = stage;
    stage = 0;
    set(&staged, 0u);
    flags = stage_flags;
    atomic_store(&neutral, flags & COLOR_LUT_NEUTRAL ? 1u : 0u);
    set(&active_crc, stage_crc);
    take_fine();
    take_cache();
    count(&generation);
    atomic_store(&active, 1u);
    return FX_OK;
}

static FxResult live_grade(const FxServiceRequest *q, FxServiceReply *a)
{
    ColorLutLive v;
    LutGradeCount n;
    if (q->bytes != sizeof(v)) return FX_ARGUMENT;
    memcpy(&v, q->data, sizeof(v));
    if (v.on > 1u || v.reserved) return FX_ARGUMENT;
    fx_lut_grade_live(v.on != 0u);
    fx_lut_grade_count(&n);
    const ColorLutLiveStatus s = {.reason = fx_lut_grade_place(), .on = v.on, .built = 1u, .total = 1u, .frames = n.frames};
    memcpy(a->data, &s, sizeof(s));
    a->bytes = (uint32_t)sizeof(s);
    return FX_OK;
}

static ColorLutStatus status(void)
{
    ColorLutStatus s = {
        .reason = fx_color_lut_place(), .kinds = 1u << COLOR_LUT_KIND_3D_YCC, .domains = COLOR_LUT_DOMAIN_PHOTO,
        .grid_max = COLOR_LUT_GRID_MAX, .active_crc32 = get(&active_crc), .active_grid = table ? table->grid : 0u,
        .generation = get(&generation), .staged = get(&staged),
        .cache_bytes = (fine ? (uint32_t)sizeof(*fine) : 0u) + (words ? LUT_CACHE_WORDS(CACHE_BITS) * 4u : 0u),
        .applied = get(&applied), .repeated = get(&repeated), .skipped = get(&skipped), .skip = get(&last_skip),
        .last_format = get(&last_format), .last_size = get(&last_size), .last_us = get(&last_us),
    };
    if (fx_lut_grade_place() == COLOR_LUT_READY) { s.kinds |= 1u << COLOR_LUT_KIND_GRADE; s.domains |= COLOR_LUT_DOMAIN_LIVE; }
    if (graded) {
        LutGradeCount n;
        fx_lut_grade_count(&n);
        s.active_grid = COLOR_LUT_GRID_GRADE;
        s.applied = n.photos;
        s.skipped = n.skipped;
        s.skip = n.skip;
        s.repeated = s.last_format = s.last_size = s.last_us = 0u;
    }
    else if (table) {                           /* at high speed the hardware does it */
        LutGradeCount n;
        fx_lut_grade_count(&n);
        s.applied += n.photos - by_grade;
    }
    return s;
}

FxResult fx_color_lut_call(FxPlatformOwner *owner, uint32_t op, const FxServiceRequest *q, FxServiceReply *a)
{
    (void)owner;
    FxResult r = FX_OK;
    if (op < COLOR_LUT_QUERY || op > COLOR_LUT_LOG) return FX_ARGUMENT;
    if (op == COLOR_LUT_LOG) return fx_lut_log_call(q, a);          /* a long picture must not keep it waiting */
    if ((op == COLOR_LUT_QUERY || op == COLOR_LUT_RESTORE) && q->bytes) return FX_ARGUMENT;
    if (!take_lock()) return FX_BUSY;
    if (op == COLOR_LUT_STAGE_BEGIN) r = begin(q);
    else if (op == COLOR_LUT_STAGE_CHUNK) r = chunk(q);
    else if (op == COLOR_LUT_COMMIT) r = commit(q);
    else if (op == COLOR_LUT_RESTORE) { stock(); drop_stage(); }
    else if (op == COLOR_LUT_LIVE && fx_lut_grade_shown()) r = live_grade(q, a);
    else if (op == COLOR_LUT_LIVE) r = fx_lut_live_call(table, get(&generation), q, a);
    if (r == FX_OK && op != COLOR_LUT_STAGE_CHUNK && op != COLOR_LUT_LIVE) {
        const ColorLutStatus s = status();
        memcpy(a->data, &s, sizeof(s));
        a->bytes = (uint32_t)sizeof(s);
    }
    open_lock();
    return r;
}

/* ---- pictures ---- */
int fx_color_lut_wanted(void) { return atomic_load(&active) != 0u; }
int fx_color_lut_neutral(void) { return atomic_load(&active) && atomic_load(&neutral); }
uint32_t fx_color_lut_crc(void) { return get(&active_crc); }

uint32_t fx_color_lut_skip(uint32_t why, uint32_t format, uint32_t size)
{
    count(&skipped);
    set(&last_skip, why);
    set(&last_format, format);
    set(&last_size, size);
    return why;
}

/* a few pixels, enough to tell a picture that was done from a new one in the same buffer */
static uint32_t look(const LutFrame *f, int sync)
{
    uint32_t h = 2166136261u;
    for (uint32_t i = 0; i < SAMPLES * SAMPLES; ++i) {
        const uint32_t row = (2u * (i / SAMPLES) + 1u) * f->height / (2u * SAMPLES);
        const uint32_t x = (2u * (i % SAMPLES) + 1u) * f->width / (2u * SAMPLES) & ~1u;
        const uint8_t *y = f->y + (size_t)row * f->y_stride + x;
        const uint8_t *uv = f->uv + (size_t)(f->flags & LUT_FRAME_420 ? row / 2u : row) * f->uv_stride + x;
        if (sync) { fx_color_lut_sync(y, 1u); fx_color_lut_sync(uv, 2u); }
        h = (h ^ y[0]) * 16777619u;
        h = (h ^ uv[0]) * 16777619u;
        h = (h ^ uv[1]) * 16777619u;
    }
    return h;
}

/* One place for each buffer: a new picture in it means that the old one is gone. Else the one not used for longest. */
static Seen *place_for(uint64_t id)
{
    Seen *s = seen;
    for (uint32_t i = 0; i < SEEN; ++i) {
        if (seen[i].id == id) return seen + i;
        if (seen[i].used < s->used) s = seen + i;
    }
    return s;
}

static uint32_t chroma_rows(const LutFrame *f) { return f->flags & LUT_FRAME_420 ? (f->height + 1u) / 2u : f->height; }

static uint64_t sum_plane(uint64_t h, const uint8_t *at, uint32_t stride, uint32_t width, uint32_t rows)
{
    for (; rows; --rows, at += stride) {
        uint32_t x = 0;
        for (; x + 8u <= width; x += 8u) {
            uint64_t v;
            __builtin_memcpy(&v, __builtin_assume_aligned(at + x, 2), 8);
            h = (h ^ v) * UINT64_C(0x9e3779b97f4a7c15);
            h ^= h >> 32;
        }
        for (; x < width; ++x) h = (h ^ at[x]) * UINT64_C(0x100000001b3);
    }
    return h;
}

/* every pixel; the caller has dropped the cached lines */
static uint64_t sum(const LutFrame *f)
{
    return sum_plane(sum_plane(1u, f->y, f->y_stride, f->width, f->height), f->uv, f->uv_stride, f->width, chroma_rows(f));
}

static void sync(const LutFrame *f)
{
    fx_color_lut_sync(f->y, (uint64_t)f->y_stride * f->height);
    fx_color_lut_sync(f->uv, (uint64_t)f->uv_stride * chroma_rows(f));
}

/* The cache is the fastest way for a picture of few colours and the slowest for one of many. */
static LutResult process(const LutFrame *f)
{
    if (fine && !(words && lut_frame_is_plain(f))) {
        if (nothing_held() && fx_lut_pair_picture(fine, f)) return LUT_OK;
        const uint32_t step = PROBE_ROWS ? PROBE_ROWS : f->height;
        LutResult r = LUT_OK;
        for (uint32_t at = 0; r == LUT_OK && at < f->height; at += step) {
            fx_lut_probe_band();
            r = lut_fine_rows(fine, f, at, step < f->height - at ? at + step : f->height);
        }
        if (r == LUT_OK) return LUT_OK;
    }
    return lut_apply_rows(table, words ? &cache : 0, f, 0, f->height);
}

uint32_t fx_color_lut_picture(const LutFrame *in, uint64_t id, uint32_t format)
{
    LutFrame f = *in;
    const uint32_t size = f.width | f.height << 16;
    uint32_t tries = 0;
    while (!take_lock()) {
        if (++tries > WAITS || !fx_color_lut_wait()) return fx_color_lut_skip(COLOR_LUT_SKIP_LOCKED, format, size);
    }
    if (!atomic_load(&active) || !table) { open_lock(); return COLOR_LUT_RESULT_PLAIN; }
    fx_lut_probe_begin(f.y, f.uv, size);
    const uint32_t start = fx_color_lut_us(), before = look(&f, 1);
    fx_lut_probe_step(PROBE_LOOK);
    uint32_t result = COLOR_LUT_SKIP_NONE;
    int synced = 0, done = 0;
    set(&last_format, format);
    set(&last_size, size);
    /* The camera encodes one picture several times: for the file size it aims at, and for a preview that shares the
     * buffer. No table may be used on it a second time, also not a new one, so COMMIT and RESTORE keep `seen`. */
    for (uint32_t i = 0; i < SEEN && !done; ++i) {
        Seen *s = seen + i;
        if (s->id != id || s->size != size || s->hash != before) continue;
        if (s->whole) {
            if (!synced) sync(&f);
            synced = 1;
            if (sum(&f) != s->sum) continue;
        }
        s->used = ++seen_time;
        done = 1;
    }
    if (done) {
        result = COLOR_LUT_RESULT_REPEATED;
        count(&repeated);
        set(&last_skip, COLOR_LUT_SKIP_NONE);
    } else {
        if (!synced) sync(&f);
        fx_lut_probe_step(PROBE_CLEAN_BEFORE);
        if (flags & COLOR_LUT_SWAP_CHROMA) f.flags |= LUT_FRAME_CRCB;
        if (process(&f) == LUT_OK) {
            fx_lut_probe_step(PROBE_TABLE);
            Seen *s = place_for(id);
            s->id = id;
            s->used = ++seen_time;
            s->size = size;
            s->hash = look(&f, 0);
            /* The table left all samples as they were, a night sky for instance: the next picture can look the same
             * and still need the table, so remember all of this one. */
            s->whole = s->hash == before;
            s->sum = s->whole ? sum(&f) : 0u;
            fx_lut_probe_step(PROBE_CHECK);
            sync(&f);
            fx_lut_probe_step(PROBE_CLEAN_AFTER);
            fx_lut_probe_end();
            count(&applied);
            set(&last_skip, COLOR_LUT_SKIP_NONE);
            set(&last_us, fx_color_lut_us() - start);
            atomic_fetch_add_explicit(&spent_us, get(&last_us), memory_order_relaxed);
            fx_lut_pair_end(get(&last_us));
        } else {
            fx_lut_pair_drop();
            result = fx_color_lut_skip(COLOR_LUT_SKIP_SIZE, format, size);
        }
    }
    open_lock();
    return result;
}
