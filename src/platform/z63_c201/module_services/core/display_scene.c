/* See display_scene.h. Two tasks come here: the module's worker (ds_resource) and the camera's display task
 * (ds_layer_switch). The display task never waits: when the lock is taken it leaves its buffer as the camera drew it
 * and the next call of the module paints it. */
#include "display_scene.h"
#include "fenestra_memory.h"
#include <stdatomic.h>

typedef struct { DsArea at; uint8_t y, u, v, none; } Box;        /* even x and w */
typedef struct { uint32_t serial, count; DsArea picture; Box box[DS_COMMANDS]; } Scene;
/* Index undo data in paint order. Never erase a stock pixel with a coincident colour/alpha. */
typedef struct {
    DsLayer layer;
    Scene painted;
    uint8_t owned[DS_PIXELS / 16u];
    uint8_t original[DS_PIXELS / 2u][4];
} Buffer;
typedef struct {
    _Atomic uint64_t token, leaving;
    _Atomic(FxPlatformOwner *) owner;
    Scene scene;
    uint32_t pixels, frames, draws, refused, missed_base;
} Client;

static _Atomic uint32_t lock, active, again, pending, stopping, missed;
static Client clients[DS_CLIENTS];
static Scene wanted;
static Buffer buffers[DS_BUFFERS];
static uint32_t serials, shown, last_us, max_us;
static _Atomic uint32_t marks[DS_COMMANDS], mark_count;    /* the colours of the present scene, for ds_mark */

static int try_lock(void) { return !atomic_exchange_explicit(&lock, 1u, memory_order_acquire); }
int ds_active(void) { return atomic_load_explicit(&active, memory_order_acquire) != 0u; }

int ds_mark(const uint8_t *c, const uint8_t *a)
{
    if (a[0] != DS_ALPHA || a[1] != DS_ALPHA || c[0] != c[1] || !ds_active()) return 0;
    const uint32_t colour = c[0] | (uint32_t)c[2] << 8 | (uint32_t)c[3] << 16, n = atomic_load_explicit(&mark_count, memory_order_acquire);
    for (uint32_t i = 0u; i < n && i < DS_COMMANDS; ++i) if (atomic_load_explicit(&marks[i], memory_order_relaxed) == colour) return 1;
    return 0;
}
void ds_disturbed(void) { if (ds_active()) atomic_store_explicit(&again, 1u, memory_order_release); }

/* ---- pixels, two at a time: they share their colour ---- */
static void pixels(Buffer *buf, int undo)
{
    const DsLayer *l = &buf->layer;
    const Scene *s = &buf->painted;
    uint32_t pair = 0u;
    for (uint32_t n = s->count; n--;) {
        const Box *b = &s->box[n];
        const DsArea *r = &b->at;
        for (uint32_t y = r->y; y < (uint32_t)r->y + r->h; ++y) {
            uint8_t *c = l->colour + (size_t)y * l->colour_stride + r->x * 2u;
            uint8_t *a = l->alpha + (size_t)y * l->alpha_stride + r->x;
            for (uint32_t x = 0; x < r->w; x += 2u, c += 4, a += 2, ++pair) {
                uint8_t *flags = &buf->owned[pair >> 3];
                uint8_t bit = (uint8_t)(1u << (pair & 7u));
                if (undo) {
                    if (!(*flags & bit) || a[0] != DS_ALPHA || a[1] != DS_ALPHA ||
                        c[0] != b->y || c[1] != b->y || c[2] != b->u || c[3] != b->v) continue;
                    memcpy(c, buf->original[pair], 4u);
                    a[0] = a[1] = 0u;
                } else if (!(a[0] | a[1])) {
                    *flags |= bit;
                    memcpy(buf->original[pair], c, 4u);
                    c[0] = c[1] = b->y; c[2] = b->u; c[3] = b->v;
                    a[0] = a[1] = DS_ALPHA;
                }
            }
        }
    }
}
static void cache(const DsLayer *l, const Scene *s)
{
    for (uint32_t i = 0u; i < s->count; ++i) ds_cam_cache(l, &s->box[i].at);
    ds_cam_barrier();
}

/* ---- buffers ---- */
static void erase(Buffer *b)
{
    if (!b->painted.count) return;
    cache(&b->layer, &b->painted);
    pixels(b, 1);
    cache(&b->layer, &b->painted);
    b->painted.count = 0u;
}
static void erase_all(void)
{
    for (uint32_t i = 0u; i < DS_BUFFERS; ++i) erase(&buffers[i]);
    shown = 0u;
}
static Buffer *buffer_at(const DsLayer *l)
{
    Buffer *empty = 0;
    for (uint32_t i = 0u; i < DS_BUFFERS; ++i) {
        Buffer *b = &buffers[i];
        if (!b->painted.count) empty = b;
        else if (b->layer.colour == l->colour && b->layer.alpha == l->alpha) return b;
        else if (b->layer.colour == l->colour || b->layer.alpha == l->alpha) return 0;
    }
    return empty; /* never evict live undo data */
}
static int same_area(const DsArea *a, const DsArea *b) { return a->x == b->x && a->y == b->y && a->w == b->w && a->h == b->h; }
static void refresh(uint64_t unit, int finished)
{
    DsArea picture;
    DsLayer l;
    if (!wanted.count || !ds_cam_live(&picture) || !same_area(&picture, &wanted.picture)) {
        erase_all();
        return;
    }
    Buffer *b = ds_cam_layer(unit, &l) ? buffer_at(&l) : 0;
    if (!b) {
        for (uint32_t i = 0; i < DS_CLIENTS; ++i)
            if (clients[i].scene.count) ++clients[i].refused;
        erase_all();
        return;
    }
    shown = 1u;
    if (!finished && b->painted.count && b->painted.serial == wanted.serial) return;
    const uint64_t start = ds_cam_ticks();
    erase(b);
    b->layer = l;
    b->painted = wanted;
    memset(b->owned, 0, sizeof b->owned);
    cache(&l, &wanted);
    pixels(b, 0);
    cache(&l, &wanted);
    for (uint32_t i = 0; i < DS_CLIENTS; ++i)
        if (clients[i].scene.count) ++clients[i].draws;
    const uint64_t rate = ds_cam_tick_rate();
    const uint64_t us = rate ? (ds_cam_ticks() - start) * 1000000u / rate : 0u;
    last_us = us > UINT32_MAX ? UINT32_MAX : (uint32_t)us;
    if (last_us > max_us) max_us = last_us;
}
static void refresh_shown(void)                 /* from the module's task */
{
    if (!ds_active()) return;
    refresh(0u, atomic_exchange_explicit(&again, 0u, memory_order_acq_rel) != 0u);
}

/* Compose in slot order. The aggregate command/pixel limits are checked before commit. */
static void compose(void)
{
    erase_all();
    wanted.count = 0;
    wanted.serial = ++serials;
    for (uint32_t i = 0; i < DS_CLIENTS; ++i) {
        const Scene *s = &clients[i].scene;
        if (!s->count) continue;
        wanted.picture = s->picture;
        for (uint32_t j = 0; j < s->count; ++j) {
            const Box *b = &s->box[j];
            atomic_store_explicit(&marks[wanted.count], b->y | (uint32_t)b->u << 8 | (uint32_t)b->v << 16,
                                  memory_order_relaxed);
            wanted.box[wanted.count++] = *b;
        }
    }
    atomic_store_explicit(&mark_count, wanted.count, memory_order_release);
    atomic_store_explicit(&active, wanted.count != 0u, memory_order_release);
    refresh_shown();
}
static void unlock(void)
{
    atomic_store_explicit(&lock, 0u, memory_order_release);
    while (atomic_load(&pending) && try_lock()) {
        atomic_store(&pending, 0u);
        int all = atomic_exchange(&stopping, 0u) != 0u;
        for (uint32_t i = 0; i < DS_CLIENTS; ++i) {
            Client *c = &clients[i];
            uint64_t leaving = atomic_exchange(&c->leaving, 0u);
            if (all || (leaving && leaving == atomic_load(&c->token))) {
                atomic_store(&c->token, 0u);
                atomic_store(&c->owner, 0);
                c->scene.count = c->pixels = 0;
            }
        }
        compose();
        atomic_store_explicit(&lock, 0u, memory_order_release);
    }
}
static void drain(void)
{
    atomic_store(&pending, 1u);
    if (try_lock()) unlock();
}
void ds_stop_all(void)
{
    atomic_store(&stopping, 1u);
    drain();
}
void ds_layer_switch(uint64_t unit)
{
    if (!ds_active()) return;
    if (!try_lock()) {
        atomic_fetch_add_explicit(&missed, 1u, memory_order_relaxed);
        atomic_store_explicit(&again, 1u, memory_order_release);
        return;
    }
    refresh(unit, 1);
    unlock();
}

/* ---- scenes ---- */
static uint8_t clamp(int32_t v) { return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v); }
static void colour_of(uint32_t rgb, Box *b)     /* BT.601, full range */
{
    const int32_t red = (int32_t)(rgb >> 16 & 255u), green = (int32_t)(rgb >> 8 & 255u), blue = (int32_t)(rgb & 255u);
    b->y = clamp((77 * red + 150 * green + 29 * blue + 128) >> 8);
    b->u = clamp((-43 * red - 85 * green + 128 * blue + 32768 + 128) >> 8);
    b->v = clamp((128 * red - 107 * green - 21 * blue + 32768 + 128) >> 8);
}
static FxResult parse_command(const FxSceneCommand *c, uint32_t i, const FxSceneSubmission *s,
                              Scene *next, uint32_t *pixels)
{
    if (!i) {
        if (c->kind != FX_SCENE_CLEAR || c->x || c->y || c->glyph) return FX_INTEGRITY;
        if (c->scale == FX_SCENE_CLEAR_TRANSPARENT) return c->rgb ? FX_INTEGRITY : FX_OK;
        return c->scale ? FX_INTEGRITY : FX_CAPABILITY;
    }
    if (c->kind == FX_SCENE_GLYPH || c->kind == FX_SCENE_IMAGE || c->kind == FX_SCENE_TEXT_UTF8) return FX_CAPABILITY;
    if (c->kind != FX_SCENE_RECT) return c->kind == FX_SCENE_CLEAR ? FX_INTEGRITY : FX_ARGUMENT;
    if (c->rgb > 0xffffffu || !c->glyph || !c->scale || c->x >= s->width || c->y >= s->height ||
        c->glyph > s->width - c->x || c->scale > s->height - c->y) return FX_BOUNDS;
    uint32_t x0 = (uint32_t)c->x * ds_cam_width / s->width;
    uint32_t x1 = ((uint32_t)c->x + c->glyph) * ds_cam_width / s->width;
    uint32_t y0 = (uint32_t)c->y * ds_cam_height / s->height;
    uint32_t y1 = ((uint32_t)c->y + c->scale) * ds_cam_height / s->height;
    x0 &= ~1u;
    x1 = (x1 + 1u) & ~1u;
    if (x1 > ds_cam_width) x1 = ds_cam_width;
    if (x1 <= x0) x1 = x0 + 2u;
    if (y1 <= y0) y1 = y0 + 1u;
    if (x1 > ds_cam_width || y1 > ds_cam_height) return FX_BOUNDS;
    Box *b = &next->box[next->count++];
    b->at = (DsArea){(uint16_t)x0, (uint16_t)y0, (uint16_t)(x1 - x0), (uint16_t)(y1 - y0)};
    colour_of(c->rgb, b);
    *pixels += (x1 - x0) * (y1 - y0);
    return *pixels > DS_PIXELS ? FX_BUDGET : FX_OK;
}
static FxResult submit(Client *client, FxPlatformOwner *owner, const FxServiceRequest *q, FxServiceReply *a)
{
    static FxSceneCommand command[DS_COMMANDS];
    static Scene next;
    FxSceneSubmission s;
    if (q->bytes == sizeof(FxSceneImageSubmission)) return FX_CAPABILITY;
    if (q->bytes != sizeof s) return FX_ARGUMENT;
    memcpy(&s, q->data, sizeof s);
    if (s.abi != FX_SCENE_ABI || s.bytes != sizeof s || !s.page || !s.commands) return FX_ARGUMENT;
    if (s.page != FX_SCENE_GLOBAL_PAGE) return FX_CAPABILITY;
    if (!s.width || !s.height || s.width > FX_SCENE_EXTENT || s.height > FX_SCENE_EXTENT || !s.count) return FX_BOUNDS;
    if (s.count > DS_COMMANDS) return FX_BUDGET;
    FxResult e = fx_platform_module_transfer(owner, s.commands, command, s.count * (uint32_t)sizeof *command, 0u);
    if (e != FX_OK) return e;
    memset(&next, 0, sizeof next);
    uint32_t pixels = 0u;
    for (uint32_t i = 0u; i < s.count; ++i) {
        e = parse_command(&command[i], i, &s, &next, &pixels);
        if (e != FX_OK) return e;
    }
    if (next.count && !ds_cam_live(&next.picture)) return FX_STATE;          /* no picture to belong to */
    uint32_t count = next.count;
    for (uint32_t i = 0; i < DS_CLIENTS; ++i) {
        Client *other = &clients[i];
        if (other == client || !other->scene.count || (next.count && !same_area(&other->scene.picture, &next.picture))) continue;
        count += other->scene.count;
        pixels += other->pixels;
    }
    if (count > DS_COMMANDS || pixels > DS_PIXELS) return FX_BUDGET;
    if (next.count) {
        for (uint32_t i = 0; i < DS_CLIENTS; ++i)
            if (!same_area(&clients[i].scene.picture, &next.picture)) clients[i].scene.count = 0;
    }
    client->pixels = 0;
    for (uint32_t i = 0; i < next.count; ++i)
        client->pixels += (uint32_t)next.box[i].at.w * next.box[i].at.h;
    client->scene = next;
    compose();
    a->value[0] = ++client->frames;
    return FX_OK;
}
static FxResult answer(Client *client, uint32_t op, const FxServiceRequest *q, FxServiceReply *a)
{
    if (q->bytes || q->arg[3]) return FX_ARGUMENT;
    if (op == FX_SCENE_QUERY) {
        const FxSceneInfo info = {FX_SCENE_ABI, sizeof info, DS_COMMANDS, FX_SCENE_EXTENT,
            1u << FX_SCENE_CLEAR | 1u << FX_SCENE_RECT, 1u, DS_CLIENTS, FX_SCENE_CAP_GLOBAL | FX_SCENE_CAP_ALPHA | FX_SCENE_CAP_VIEW};
        memcpy(a->data, &info, sizeof info);
        a->bytes = sizeof info;
        return FX_OK;
    }
    if (op == FX_SCENE_HIDE) { client->scene.count = 0; compose(); return FX_OK; }
    if (op == FX_SCENE_STATUS) {
        refresh_shown();
        a->value[0] = client->frames; a->value[1] = shown && client->scene.count; a->value[2] = client->scene.count ? 1u : 0u; a->value[3] = 0u;
        return FX_OK;
    }
    if (op == FX_SCENE_VIEW) {
        DsArea p = {0u, 0u, 0u, 0u};
        refresh_shown();                        /* a clean screen has no layer switches of its own */
        const int live = ds_cam_live(&p);
        if (!live) p = (DsArea){0u, 0u, 0u, 0u};
        const FxSceneView v = {FX_SCENE_ABI, sizeof v, live ? FX_SCENE_VIEW_LIVE : 0u, ds_cam_width, ds_cam_height, p.x, p.y, p.w, p.h,
                               client->draws, client->refused, atomic_load(&missed) - client->missed_base, last_us, max_us};
        memcpy(a->data, &v, sizeof v);
        a->bytes = sizeof v;
        return FX_OK;
    }
    return op == FX_SCENE_CAPACITY || op == FX_SCENE_SET_ZORDER ? FX_CAPABILITY : FX_ARGUMENT;
}

static Client *lookup(uint64_t token)
{
    for (uint32_t i = 0; i < DS_CLIENTS; ++i)
        if (atomic_load(&clients[i].token) == token) return &clients[i];
    return 0;
}
void ds_hide(uint64_t token)
{
    if (!token || !try_lock()) return;
    Client *client = lookup(token);
    if (client) { client->scene.count = 0; compose(); }
    unlock();
}
FxResult ds_resource(uint32_t op, FxPlatformOwner *owner, uint64_t token, uint64_t *cookie,
                     const FxServiceRequest *q, FxServiceReply *a)
{
    if (!owner || !token || !cookie) return FX_ARGUMENT;
    if (op == FX_RESOURCE_DETACH || op == FX_RESOURCE_PANIC) {
        Client *c = lookup(token);
        if (*cookie != token || !c) return FX_OK;
        if (atomic_load(&c->owner) != owner) return FX_STALE;
        *cookie = 0u;
        atomic_store(&c->leaving, token);
        drain();
        return FX_OK;
    }
    if (!try_lock()) return FX_BUSY;
    Client *c = lookup(token);
    FxResult e = FX_OK;
    if (a) a->bytes = 0u;
    if (op == FX_RESOURCE_ATTACH) {
        if (*cookie || c || !(c = lookup(0u))) e = FX_BUSY;
        else {
            c->frames = c->draws = c->refused = c->pixels = c->scene.count = 0;
            c->missed_base = atomic_load(&missed);
            atomic_store(&c->owner, owner);
            atomic_store(&c->token, token);
            *cookie = token;
        }
    } else if (op != FX_RESOURCE_CALL || !q || !a) e = FX_ARGUMENT;
    else if (!c || atomic_load(&c->owner) != owner || *cookie != token) e = FX_STALE;
    else if (q->arg[2] == FX_SCENE_SUBMIT && !q->arg[3]) e = submit(c, owner, q, a);
    else e = q->arg[2] > UINT32_MAX ? FX_ARGUMENT : answer(c, (uint32_t)q->arg[2], q, a);
    unlock();
    return e;
}
